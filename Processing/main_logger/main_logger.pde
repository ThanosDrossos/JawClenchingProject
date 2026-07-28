/*
 * main_logger — desktop session logger for the Jaw Clenching Project
 *
 * Joins the device's multicast group, draws the live EMG spectrum, and writes
 * every event to CSV. Two files are produced per session under data/RECORDINGS/:
 *
 *   <date>.csv          human-readable event log (clenching, beeps, alarms, ...)
 *   RAW/<date>_RAW.csv  every classification with its SVM score, for offline analysis
 *
 * The device closes the session by sending TRACKING_STOP (three short button
 * presses), which quits this sketch and flushes both files.
 *
 * KIT — Ubiquitous Computing, WS 2025/26
 */

import java.net.*;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.text.SimpleDateFormat;
import java.util.Date;

// ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~
// Configuration
// ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~

String csv_folder_path = "RECORDINGS/";

// Print every received classification to the console. Very noisy: a batch of
// 150 elements arrives roughly once per second.
boolean verbose_logging = false;

// Frequency band highlighted in the spectrum, where jaw muscle activity shows up
int muscleMinFreq = 80;
int muscleMaxFreq = 230;

// Multicast group shared with the device. It announces the real values on
// connect, so these are only the defaults until the first parameter packet.
String multicastGroup = "239.255.0.1";
int serverPort = 4000;      // Device -> host: events, classifications, spectrum
int sendserverPort = 4001;  // Host -> device: control codes

int sampleCount = 64;           // Matches samples in Settings.h
long samplingFrequency = 1000;  // Matches samplingFrequency in Settings.h

float maxHeight = 600;  // Full-scale bar height used by the dB axis labels

// ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~
// Event protocol — must stay in sync with runtime_variables.hpp
// ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~

final byte CLENCH_START = 0;
final byte CLENCH_STOP = 1;
final byte BUTTON_PRESS = 2;
final byte ALARM_START = 3;
final byte BEEP = 4;
final byte UDP_ALARM_CONFIRMED = 5;
final byte DETECTED = 6;
final byte CONTINUED = 7;
final byte ALARM_STOP = 8;
final byte TRACKING_STOP = 9;
final byte USING_ANDROID = 10;
final byte EVALUATION_RESULT = 11;
final byte SET_EVALUATION_THRESHOLD = 12;
final byte DO_NOT_BEEP_ARDUINO = 13;
final byte ALARM_ARDUINO_EVEN_WITH_ANDROID = 14;
final byte CHECK_VERSION = 15;
final byte CONFIRM_ANDROID_ALARM_STOPPED = 16;
final byte DO_NOT_ALARM = 17;
final byte DO_NOT_BEEP = 18;
final byte SET_VIBRATION_ENABLED = 19;
final byte SET_BUZZER_ENABLED = 20;
final byte GET_OUTPUT_SETTINGS = 21;
final byte OUTPUT_SETTINGS_RESPONSE = 22;

// Size of one packed data_element on the wire: 4 (timestamp) + 1 (bool) + 4 (float)
final int dataelementbytes = 9;

// ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~
// State
// ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~

double[] fftData;

MulticastSocket udpSocket;
InetAddress serverAddress;
byte[] udpBuffer = new byte[5096];

MulticastSocket sendudpSocket;
InetAddress sendserverAddress;

PrintWriter file_out;
PrintWriter file_raw_out;

long cstart = 0;
boolean alarmed = false;
boolean clenching = false;

// Mirror of the device's output state, refreshed by OUTPUT_SETTINGS_RESPONSE
boolean device_buzzer_enabled = true;
boolean device_vibration_enabled = false;
int device_version = -1;

// Latest SVM score, only populated while the device is streaming
float last_score = 0;
int last_threshold = 0;
boolean last_classification = false;
boolean have_score = false;

// Device uptime is relative to its own boot. These track the offset so that a
// mid-session reset of the device does not rewind the timestamps in the CSV.
boolean did_print_sync = false;
long last_millis_raw = 0, sync_millis = 0, local_sync_millis = 0;
long timestamp_difference_add = 0;

// ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~
// CSV output
// ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~

String formatted_now() {
  return String.format("%02d:%02d", hour(), minute());
}

void append_csv(String[] data, PrintWriter out) {
  for (int i = 0; i < data.length; i++) {
    if (i != 0)
      out.print(";");
    out.print(data[i]);
  }
  out.println();

  out.flush();
}

// Returns a path that does not exist yet, appending " (n)" if needed, so a
// second session on the same day never overwrites the first.
String get_new_filename(String baseName, String extension, String folder_path) {
  if (!folder_path.endsWith("/")) {
    folder_path += "/";
  }

  String relativePath = folder_path + baseName + extension;
  File file = new File(dataPath(relativePath));

  int count = 1;
  while (file.exists()) {
    relativePath = folder_path + baseName + " (" + count + ")" + extension;
    file = new File(dataPath(relativePath));
    count++;
  }

  return dataPath(relativePath);
}

// Processing does not call a shutdown hook by itself, so one is registered here
// to make sure both writers are closed when the window is dismissed.
DisposeHandler dh;

public class DisposeHandler {
  DisposeHandler(PApplet pa) {
    pa.registerMethod("dispose", this);
  }

  public void dispose() {
    exiting();
  }
}

void exiting() {
  println("Closing sketch");
  append_csv(new String[]{String.valueOf(millis()), formatted_now(), "End", "Tracking ended"}, file_out);
  file_out.flush();
  file_out.close();

  file_raw_out.flush();
  file_raw_out.close();
}

// ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~
// Setup
// ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~

void setup() {
  dh = new DisposeHandler(this);

  size(1280, 720);

  Date currentDate = new Date();
  SimpleDateFormat formatter = new SimpleDateFormat("yyyy-MM-dd");
  String formattedDate = formatter.format(currentDate);

  String filename1 = get_new_filename(formattedDate, ".csv", csv_folder_path);
  String filename2 = get_new_filename(formattedDate, "_RAW.csv", csv_folder_path + "RAW/");

  file_out = createWriter(filename1);
  append_csv(new String[]{"Millis", "Time", "Event", "Notes", "Duration (seconds)"}, file_out);
  append_csv(new String[]{String.valueOf(millis()), formatted_now(), "Start", "Tracking started. Date: " + formattedDate}, file_out);

  file_raw_out = createWriter(filename2);
  append_csv(new String[]{"Millis", "Classification", "Classification int"}, file_raw_out);

  println("Creating files: " + filename1 + " " + filename2);

  file_out.flush();
  file_raw_out.flush();

  try {
    // Receiving socket: bound to the event port and joined to the group.
    // joinGroup only looks at the address, the port of the SocketAddress is ignored.
    udpSocket = new MulticastSocket(serverPort);
    serverAddress = InetAddress.getByName(multicastGroup);
    NetworkInterface netIf = NetworkInterface.getByInetAddress(InetAddress.getLocalHost());
    udpSocket.joinGroup(new InetSocketAddress(serverAddress, serverPort), netIf);

    // Sending socket for control codes on the second port
    sendudpSocket = new MulticastSocket();
    sendserverAddress = InetAddress.getByName(multicastGroup);
    NetworkInterface sendnetIf = NetworkInterface.getByInetAddress(InetAddress.getLocalHost());
    sendudpSocket.joinGroup(new InetSocketAddress(sendserverAddress, sendserverPort), sendnetIf);

    println(String.format("Listening for UDP packets on port %d...", serverPort));
  }
  catch (Exception e) {
    e.printStackTrace();
  }

  fftData = new double[sampleCount / 2];

  // Ask for the current output state. Ignored if the device is not up yet —
  // press 'r' to retry once it has joined the group.
  send_udp_code(GET_OUTPUT_SETTINGS);

  background(255);
}

// Sends a control code to the device (see the event protocol above).
// Some commands carry a payload byte, hence the varargs.
void send_udp_code(byte... payload) {
  try {
    DatagramPacket sendPacket = new DatagramPacket(payload, payload.length, sendserverAddress, sendserverPort);
    sendudpSocket.send(sendPacket);
    println("Sent: " + payload[0] + (payload.length > 1 ? " (" + payload[1] + ")" : ""));
  }
  catch (Exception e) {
    e.printStackTrace();
  }
}

/* Keyboard control. The device's vibration motor starts disabled on every boot,
 * and these are the only commands in this repository that can switch it on.
 *
 *   v  toggle the vibration motor      b  toggle the buzzer
 *   r  re-read the device output state i  ask for the firmware version
 */
void keyPressed() {
  switch (key) {
  case 'v':
    send_udp_code(SET_VIBRATION_ENABLED, (byte)(device_vibration_enabled ? 0 : 1));
    break;
  case 'b':
    send_udp_code(SET_BUZZER_ENABLED, (byte)(device_buzzer_enabled ? 0 : 1));
    break;
  case 'r':
    send_udp_code(GET_OUTPUT_SETTINGS);
    break;
  case 'i':
    send_udp_code(CHECK_VERSION);
    break;
  }
}

// ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~
// Visualisation
// ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~

void draw() {
  background(255);

  drawScale();
  drawFFTBars();

  fill(0);
  textAlign(CENTER, CENTER);
  text(String.format("Sampling Frequency: %d Hz, Samples: %d", samplingFrequency, sampleCount), width/2, 45);

  displayTopFrequencies();
  displayStatus();

  // Blocks until the next packet arrives, which paces the whole sketch
  if (udpSocket != null) {
    listenForUDP();
  }
}

// Device state and key bindings, bottom left
void displayStatus() {
  fill(0);
  textSize(11);
  textAlign(LEFT, CENTER);

  String state = "Buzzer: " + (device_buzzer_enabled ? "on" : "off")
    + "   Vibration: " + (device_vibration_enabled ? "on" : "off")
    + (device_version >= 0 ? "   Firmware: v" + device_version : "");
  text(state, 60, height - 22);
  text("[v] vibration   [b] buzzer   [r] refresh   [i] version", 60, height - 8);

  if (have_score) {
    textAlign(RIGHT, CENTER);
    text(String.format("SVM score: %.1f / threshold %d  ->  %s",
      last_score, last_threshold, last_classification ? "CLENCHING" : "relaxed"),
      width - 60, height - 22);
  }
}

// Horizontal gridlines with a linear scale on the left and a dB scale next to it
void drawScale() {
  float scaleStep = 30;
  int scaleSteps = 5;

  stroke(0);
  line(50, 60, 50, height - 60);

  for (int i = 0; i <= scaleSteps; i++) {
    float yPos = map(i, 0, scaleSteps, 60, height - 60);
    line(60, yPos, width - 60, yPos);
    textSize(10);
    fill(0);
    textAlign(CENTER, CENTER);
    text(String.format("%.1f", i * scaleStep), 30, yPos);
  }

  for (int i = 0; i <= 5; i++) {
    float yPos = map(i, 0, 5, height - 60, 60);
    float dbValue = 20 * log(i * maxHeight / 5 + 1);
    textSize(10);
    fill(0);
    textAlign(CENTER, CENTER);
    text(String.format("%.1f dB", dbValue), 20, yPos);
  }
}

// One bar per FFT bin. Bins inside the jaw muscle band are drawn in red.
void drawFFTBars() {
  float binWidth = samplingFrequency / (sampleCount);

  for (int i = 0; i < fftData.length; i++) {
    float magnitude = (float)fftData[i];
    float x = map(i, 0, fftData.length, 60, width - 60);
    float y = height - 60 - magnitude;

    if (i * binWidth >= muscleMinFreq && i * binWidth <= muscleMaxFreq) {
      fill(255, 0, 0);
    } else {
      fill(100);
    }

    rect(x, y, 6, magnitude);

    // Frequency label, rotated to fit under the bar
    long frequency = (long)(i * binWidth);
    pushMatrix();
    translate(x + 3, height - 40);
    rotate(HALF_PI);
    textSize(10);
    textAlign(CENTER, CENTER);
    text(String.format("%d Hz", frequency), 0, 0);
    popMatrix();
  }
}

// The three strongest bins, as a quick sanity check on electrode placement
void displayTopFrequencies() {
  ArrayList<int[]> topFrequencies = new ArrayList<int[]>();

  for (int i = 0; i < fftData.length; i++) {
    topFrequencies.add(new int[]{i, (int)(fftData[i])});
  }

  topFrequencies.sort((a, b) -> Integer.compare(b[1], a[1]));

  fill(0);
  textSize(12);
  textAlign(CENTER, CENTER);
  text("Top 3 Frequencies:", width/2, 65);

  long avg = 0;
  int shown = min(3, topFrequencies.size());
  for (int i = 0; i < shown; i++) {
    int index = topFrequencies.get(i)[0];
    float frequency = index * (samplingFrequency / sampleCount);
    float magnitude = (float)fftData[index];
    text(String.format("Freq: %.1f Hz, Mag: %.2f", frequency, magnitude), width/2, 60 + 25 + i * 15);
    avg += frequency;
  }

  if (shown > 0) {
    avg /= shown;
    text(String.format("Avg high freq: %d Hz", avg), width/2, 60 + 75);
  }
}

// ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~
// Networking
// ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~

void listenForUDP() {
  DatagramPacket packet = new DatagramPacket(udpBuffer, udpBuffer.length);
  try {
    udpSocket.receive(packet);  // Blocks until a packet is received
    processData(packet.getData(), packet.getLength());
  }
  catch (Exception e) {
    e.printStackTrace();
  }
}

/* Packets carry no header — they are told apart by their length:
 *   1 byte                           event code
 *   3 bytes                          version or output-settings reply
 *   4 bytes                          sampling parameters
 *   11 bytes                         live SVM evaluation result
 *   multiple of dataelementbytes     batch of classifications
 *   anything else                    raw FFT spectrum (one float per bin)
 *
 * A spectrum is (samples / 2) * 4 bytes and a batch is elements_size * 9, so
 * neither can collide with the short fixed-size replies above.
 */
void processData(byte[] data, int length) {
  if (verbose_logging) println("Packlen: " + length);

  try {
    if (length == 3 && (data[0] & 0xFF) == OUTPUT_SETTINGS_RESPONSE) {
      device_buzzer_enabled = (data[1] != 0);
      device_vibration_enabled = (data[2] != 0);
      println("Device outputs -> buzzer: " + device_buzzer_enabled + ", vibration: " + device_vibration_enabled);
    } else if (length == 3 && (data[0] & 0xFF) == CHECK_VERSION) {
      device_version = (data[1] & 0xFF) | ((data[2] & 0xFF) << 8);
      println("Device firmware version: " + device_version);
    } else if (length == 11 && (data[0] & 0xFF) == EVALUATION_RESULT) {
      last_score = ByteBuffer.wrap(data, 1, 4).order(ByteOrder.LITTLE_ENDIAN).getFloat();
      last_classification = (data[5] != 0);
      last_threshold = ByteBuffer.wrap(data, 6, 4).order(ByteOrder.LITTLE_ENDIAN).getInt();
      have_score = true;
    } else if (length == 4) {
      samplingFrequency = ((data[0] & 0xFF) | ((data[1] & 0xFF) << 8));  // Little-endian uint16_t
      sampleCount = ((data[2] & 0xFF) | ((data[3] & 0xFF) << 8));

      fftData = new double[sampleCount / 2];

      println("Received Parameters: fs=" + samplingFrequency + ", samples=" + sampleCount);

      background(255);
    } else if (length % dataelementbytes == 0) {
      long millisforsync = millis();

      int count = length / dataelementbytes;

      for (int i = 0; i < count; i++) {
        int offset = i * dataelementbytes;

        long timestamp = (ByteBuffer.wrap(data, offset, 4).order(ByteOrder.LITTLE_ENDIAN).getInt() & 0xFFFFFFFFL) + timestamp_difference_add;
        boolean value = (data[offset + 4] != 0);
        float fvalue = ByteBuffer.wrap(data, offset + 5, 4).order(ByteOrder.LITTLE_ENDIAN).getFloat();

        // A timestamp going backwards means the device rebooted. Estimate how
        // long it was down and shift every later timestamp by that amount, so
        // the session stays on one continuous timeline.
        if (timestamp < last_millis_raw) {
          long offstart = (sync_millis + (last_millis_raw - local_sync_millis));
          long offtime = millisforsync - offstart;
          timestamp_difference_add = (last_millis_raw) + (offtime);
          append_csv(new String[]{String.valueOf(millisforsync), formatted_now(), "ResetDetected", "Looks like arduino was reset here. It was down for approximately " + offtime + "ms."}, file_out);
          append_csv(new String[]{String.valueOf(millisforsync), formatted_now(), "ResetDetectedStartMs", String.valueOf(offstart)}, file_out);
          append_csv(new String[]{String.valueOf(millisforsync), formatted_now(), "ResetDetectedEndMs", String.valueOf(offstart + offtime)}, file_out);
          timestamp += timestamp_difference_add;
        }

        if (i == count - 1) {
          last_millis_raw = timestamp;
        }

        append_csv(new String[]{String.valueOf(timestamp), String.valueOf(value), String.valueOf((int)fvalue)}, file_raw_out);
        if (verbose_logging) println("Received RAW:\t" + timestamp + "\t" + value + "\t" + ((int)fvalue));
      }

      // Record the offset between device uptime and host clock once, so the RAW
      // file can be aligned with the event log afterwards.
      if (!did_print_sync) {
        did_print_sync = true;
        sync_millis = millisforsync;
        local_sync_millis = ByteBuffer.wrap(data, (count - 1) * dataelementbytes, 4).order(ByteOrder.LITTLE_ENDIAN).getInt() & 0xFFFFFFFFL;
        append_csv(new String[]{String.valueOf(millisforsync), formatted_now(), "Sync", String.valueOf(local_sync_millis)}, file_out);
      }
    } else if (length == 1) {
      handleEvent(data[0] & 0xFF);
    } else {
      // Raw spectrum: one little-endian float per bin
      int numBins = min((length) / 4, fftData.length);

      for (int i = 0; i < numBins; i++) {
        fftData[i] = ByteBuffer.wrap(data, (i * 4), 4).order(ByteOrder.LITTLE_ENDIAN).getFloat();
      }
    }
  }
  catch (Exception e) {
    println("Error processing data: " + e.getMessage());
  }
}

void handleEvent(int val) {
  switch(val) {
  default:
    println("Received unrecognized byte value: " + val);
    break;

  case CLENCH_START:
    append_csv(new String[]{String.valueOf(millis()), formatted_now(), "Clenching", "STARTED"}, file_out);
    cstart = millis();
    clenching = true;
    break;

  case CLENCH_STOP:
    clenching = false;
    append_csv(new String[]{String.valueOf(millis()), formatted_now(), "Clenching", "STOPPED", String.valueOf((millis() - cstart) / 1000.0)}, file_out);
    break;

  case BUTTON_PRESS:
    append_csv(new String[]{String.valueOf(millis()), formatted_now(), "Button"}, file_out);
    // A button press dismisses the alarm and ends any running clenching event
    if (alarmed)
      append_csv(new String[]{String.valueOf(millis()), formatted_now(), "Alarm", "STOPPED"}, file_out);
    if (clenching) {
      clenching = false;
      append_csv(new String[]{String.valueOf(millis()), formatted_now(), "Clenching", "STOPPED", String.valueOf((millis() - cstart) / 1000.0)}, file_out);
    }
    alarmed = false;
    break;

  case ALARM_START:
    append_csv(new String[]{String.valueOf(millis()), formatted_now(), "Alarm", "STARTED"}, file_out);
    alarmed = true;
    break;

  case ALARM_STOP:
    append_csv(new String[]{String.valueOf(millis()), formatted_now(), "Alarm", "STOPPED"}, file_out);
    alarmed = false;
    break;

  case BEEP:
    append_csv(new String[]{String.valueOf(millis()), formatted_now(), "Beep", "WARNING BEEP"}, file_out);
    break;

  case UDP_ALARM_CONFIRMED:
    println("Confirmed alarm via UDP");
    break;

  case DETECTED:
    append_csv(new String[]{String.valueOf(millis()), formatted_now(), "CLENCHING", "FIRST DETECTION"}, file_out);
    break;

  case CONTINUED:
    append_csv(new String[]{String.valueOf(millis()), formatted_now(), "CLENCHING", "CONTINUED"}, file_out);
    break;

  case USING_ANDROID:
    append_csv(new String[]{String.valueOf(millis()), formatted_now(), "ANDROID", "Using android from here"}, file_out);
    break;

  case TRACKING_STOP:
    // Triple button press on the device: close the session
    exit();
    break;
  }
}
