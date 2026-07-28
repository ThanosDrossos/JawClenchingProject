/*
 * fft_recorder_for_training — collects the training set for the SVM
 *
 * Listens to the device's FFT stream (enable it with a long button press) and
 * writes each received spectrum as one CSV row, into whichever class is being
 * recorded. The two files it produces are the input of
 * data_classification_training.py:
 *
 *   clenching.csv      spectra recorded while the jaw is clenched
 *   non_clenching.csv  spectra recorded while relaxed, including movement,
 *                      swallowing, coughing — everything that must not trigger
 *
 * Keys:  c  record clenching     n  record non-clenching
 *        s  save and quit        any other key  pause recording
 *
 * Both classes should end up with a comparable number of rows, otherwise the
 * model is biased towards whichever one was recorded longer.
 *
 * KIT — Ubiquitous Computing, WS 2025/26
 */

import java.net.*;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.io.*;
import java.text.DecimalFormat;
import java.text.DecimalFormatSymbols;
import java.util.Locale;

PrintWriter clenchingFile, nonClenchingFile;
boolean recordingClenching = false;
boolean recordingNonClenching = false;

int rowsClenching = 0;
int rowsNonClenching = 0;

// Multicast group shared with the device — same values as in main_logger
String multicastGroup = "239.255.0.1";
int serverPort = 4000;

MulticastSocket udpSocket;
InetAddress serverAddress;
byte[] udpBuffer = new byte[2048];

// Size of one packed data_element on the wire, see runtime_variables.hpp.
// Classification batches must not be mistaken for spectrum data.
final int dataelementbytes = 9;

float[] fftData;

void setup() {
  size(400, 200);

  clenchingFile = createWriter("clenching.csv");
  nonClenchingFile = createWriter("non_clenching.csv");

  try {
    udpSocket = new MulticastSocket(serverPort);
    serverAddress = InetAddress.getByName(multicastGroup);
    NetworkInterface netIf = NetworkInterface.getByInetAddress(InetAddress.getLocalHost());
    udpSocket.joinGroup(new InetSocketAddress(serverAddress, serverPort), netIf);

    println(String.format("Listening for UDP packets on port %d...", serverPort));
  }
  catch (Exception e) {
    e.printStackTrace();
  }

  println("Recording stopped, press c,n,s for actions");
}

void draw() {
  listenForUDP();

  // fftData stays null until the first spectrum arrives, which only happens
  // once FFT streaming is enabled on the device with a long button press.
  if (fftData != null) {
    if (recordingClenching) {
      saveData(clenchingFile, fftData);
      rowsClenching++;
    } else if (recordingNonClenching) {
      saveData(nonClenchingFile, fftData);
      rowsNonClenching++;
    }
  }

  background(255);
  fill(0);
  textAlign(CENTER, CENTER);
  text("Recording: " + (recordingClenching ? "Clenching" : recordingNonClenching ? "Non Clenching" : "Nothing"), width/2, height/2 - 20);

  if (fftData == null) {
    text("Waiting for FFT stream (long-press the device button)", width/2, height/2 + 10);
  } else {
    text("Rows — clenching: " + rowsClenching + "   non-clenching: " + rowsNonClenching, width/2, height/2 + 10);
  }
}

void keyPressed() {
  if (key == 'c') {
    recordingClenching = true;
    recordingNonClenching = false;
    println("Recording Clenching...");
  } else if (key == 'n') {
    recordingClenching = false;
    recordingNonClenching = true;
    println("Recording Non Clenching...");
  } else if (key == 's') {
    clenchingFile.flush();
    clenchingFile.close();
    nonClenchingFile.flush();
    nonClenchingFile.close();
    println("Files saved! clenching: " + rowsClenching + " rows, non-clenching: " + rowsNonClenching + " rows");
    exit();
  } else {
    recordingClenching = false;
    recordingNonClenching = false;
    println("Recording stopped, press c,n,s for actions");
  }
}

// One spectrum per line, using a US locale so the decimal separator stays a dot
// regardless of the system setting — pandas reads these files back.
void saveData(PrintWriter file, float[] data) {
  DecimalFormat df = new DecimalFormat("#.##########", DecimalFormatSymbols.getInstance(Locale.US));
  boolean first = true;
  for (float val : data) {
    file.print((first ? "" : ",") + df.format(val));
    if (first) first = false;
  }
  file.println();
}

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

/* Only two packet kinds matter here: the 4-byte parameter packet, which sizes
 * the buffer, and the raw spectrum. Event codes and classification batches are
 * skipped explicitly, so they can never be mistaken for spectrum data and end
 * up as a corrupted row in the training set.
 */
void processData(byte[] data, int length) {
  try {
    if (length == 4) {
      int samplingFrequency = ((data[0] & 0xFF) | ((data[1] & 0xFF) << 8));  // Little-endian uint16_t
      int sampleCount = ((data[2] & 0xFF) | ((data[3] & 0xFF) << 8));

      fftData = new float[sampleCount / 2];

      println("Received Parameters: fs=" + samplingFrequency + ", samples=" + sampleCount);

      background(255);
    } else if (length == 1 || length == 3 || length == 11 || (length % dataelementbytes == 0)) {
      // Event code, version/settings reply, evaluation result, or a batch of
      // classifications — none of them are spectrum data
    } else if (fftData != null) {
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
