/* ---------------------------------------------- */
// Script designed to run on the CFR "DAQ Master" dashboard ESP32 datalogger (ESP32 Dev Module)
// 
// Required package downloads:
//    Boards Manager:
//       esp32
//    Library Manager:
//       ESP32-TWAI-CAN
//       Esp_Software_Serial
/* ---------------------------------------------- */

#include <ESP32-TWAI-CAN.hpp>
#include <SoftwareSerial.h>
#include <SPI.h>
#include <SD.h>

// Pin Assignments

#define DAQ_BUTTON_PIN   35
#define CAN_TX_PIN       17
#define CAN_RX_PIN       16

#define DASH_TX_PIN      22
#define DASH_RX_PIN      21

#define SD_CS             5
#define SD_CLK           18
#define SD_MISO          19
#define SD_MOSI          23

// -------------------


// SD Card SPI Variables

bool sdCardInitialized = false;
const unsigned long SD_Init_Timeout = 500; // ms

File dataFile;
uint8_t dataBuffer[512]; // 512-character-long buffer to write to SD card
int dataBufferPosition = 0;

bool collectingData = false;

const String sdDataHeaders[23] = {
  "FLSus"/*0*/, "FRSus"/*1*/, "RLSus"/*2*/, "RRSus"/*3*/,
  "FLSpeed"/*4*/, "FRSpeed"/*5*/, "RLSpeed"/*6*/, "RRSpeed"/*7*/,
  "Steering"/*8*/,
  "RPM"/*9*/,
  "ECT"/*10*/,
  "TPS"/*11*/
  "BattVolt"/*12*/,
  "OilP"/*13*/,
  "Gear"/*14*/,
  "Brake"/*15*/,
  "FAccX"/*16*/, "FAccY"/*17*/, "FAccZ"/*18*/,
  "RAccX"/*19*/, "RAccY"/*20*/, "RAccZ"/*21*/,
  ""/*22*/
};

uint8_t currentDAQProfile[22] = {
  0, 1, 2, 3,
  4, 5, 6, 7,
  8,
  9,
  10,
  11,
  12,
  13,
  14,
  15,
  16, 17, 18,
  19, 20, 21
};

// -------------------


// Local Variable Assignments

float FLSus = 0.0;
float FRSus = 0.0;
float RLSus = 0.0;
float RRSus = 0.0;

uint8_t FLSpeed = 0;
uint8_t FRSpeed = 0;
uint8_t RLSpeed = 0;
uint8_t RRSpeed = 0;

float SteeringAngle = 0.0;
uint16_t RPMVal = 0;
float ECTVal = 0.0;
float TPS = 0.0;
float BattVolt = 0.0;
bool OilP = false;
uint8_t GearVal = 0;

float FAccX;
float FAccY;
float FAccZ;

float RAccX;
float RAccY;
float RAccZ;

// -------------------


// Constant Value Assignments

const unsigned long button_Debounce_Millis = 50;
const unsigned long DAQ_Button_Hold_Millis = 1000;

uint8_t nullSetSerial[] = {0,0};
uint8_t oneSerial[] = {1,0};
uint8_t nullSetCAN[] = {0,0,0,0,0,0,0,0};

const unsigned long serialWriteTimeout = 100; // ms

// -------------------


// CAN Settings

const uint32_t DATA_REQUEST_CAN_ID = 0x0FF00000; // CAN ID for DAQ Master's transmit request

const uint32_t DAQA_CAN_ID = 0x0CFFF000;         // CAN ID for DAQ Protocol A
const uint32_t DAQB_CAN_ID = 0x0CFFF001;         // CAN ID for DAQ Protocol B
const uint32_t PE6_CAN_ID = 0x0CFFF548;          // CAN ID for PE6
const uint32_t PE4_CAN_ID = 0x0CFFF348;          // CAN ID for PE4
const uint32_t PE1_CAN_ID = 0x0CFFD048;          // CAN ID for PE1

const uint8_t FrontDAQ_ID = 0xB7;                // Module ID for front DAQ module
const uint8_t RearDAQ_ID = 0xBB;                 // Module ID for rear DAQ module
const uint8_t ExtraDAQ_ID = 0xC5;                // Module ID for extra DAQ module

const int CAN_Bit_Rate = 125; // Mb/s
const int CAN_TX_Timeout = 10; // ms
const int CAN_RX_Timeout = 10; // ms

// -------------------


// Serial IDs

#define START_BYTE    0x91
#define END_BYTE      '\n'
#define ACK_BYTE      0xF7

#define RPM_ID        0x81
#define Gear_ID       0x82
#define BattVolt_ID   0x83
#define ECT_ID        0x84
#define Speed_ID      0x85
#define Button_ID     0x86
#define DAQStart_ID   0x87

enum dataType {
  RPM,
  GEAR,
  BATTERYVOLTS,
  ECT,
  SPEED,
  BUTTON,
  DAQTOGGLE
};

// -------------------

EspSoftwareSerial::UART dashSerial;

void setup() {

  // Serial startup
  Serial.begin(115200);
  while(!Serial);
  dashSerial.begin(57600, EspSoftwareSerial::SWSERIAL_8E1, DASH_RX_PIN, DASH_TX_PIN, false);
  while(!dashSerial);

  
  // Set CAN pins
	ESP32Can.setPins(CAN_TX_PIN, CAN_RX_PIN);
	
  // Set CAN Queue Buffer Size
  ESP32Can.setRxQueueSize(100);
	ESP32Can.setTxQueueSize(100);

  // Set CAN bitrate to 500kb/s
  ESP32Can.setSpeed(ESP32Can.convertSpeed(CAN_Bit_Rate));

  // Initialize CAN bus
  if(!ESP32Can.begin()) {
    Serial.println("CAN bus failed to initialize");
  }

  // Initialize SD Card
  startSDCard();

  // Pinmode Assignments
  pinMode(DAQ_BUTTON_PIN, INPUT);

  Serial.println("Setup Complete");
}



bool prevDAQButtonState = false;
bool buttonDebouncePeriod = false;
unsigned long buttonPressStartTime = 0;

CanFrame rxFrame;

void loop() {
  unsigned long loopTime = millis();

  // Flushing CAN buffer
  Serial.println(ESP32Can.inRxQueue());


  // Button Press Logic
  bool DAQButtonState = digitalRead(DAQ_BUTTON_PIN);

  if(DAQButtonState && !prevDAQButtonState && !buttonDebouncePeriod){
    buttonDebouncePeriod = true;
    buttonPressStartTime = loopTime;
  }

  // Button Debounce Logic (makes sure the button does not rebound and immediately turn off)
  if(buttonDebouncePeriod){
    if(loopTime > (buttonPressStartTime + button_Debounce_Millis)){
      buttonDebouncePeriod = false;
    } else {
      DAQButtonState = true;
    }
  }

  // Button Hold Logic, activates DAQ after being held
  if(!DAQButtonState && prevDAQButtonState){

    // Button was held long enough to activate data collection
    if(loopTime > (buttonPressStartTime + DAQ_Button_Hold_Millis)){

      // Start or stop recording data to SD
      if(collectingData){
        // Stop sending data to SD card
        stopRecordingSDData();
        // Send DAQ toggle message to dash
        writeSerialData(DAQTOGGLE, nullSetSerial);
      } else {
        // Start sending data to SD card
        startRecordingSDData();
        // Send DAQ toggle message to dash
        writeSerialData(DAQTOGGLE, oneSerial);
      }

      // Send DAQ toggle to CAN bus
      sendCANMessage(DATA_REQUEST_CAN_ID, nullSetCAN);

    } else { // Standard Button Press
      // Send button press message to dash
      writeSerialData(BUTTON, nullSetSerial);
    }
  }


  // Temporary receive variables
  bool neutral = true;

  // CAN receive logic
  while(ESP32Can.readFrame(rxFrame, CAN_RX_Timeout)){
    if(rxFrame.identifier == DAQA_CAN_ID){
      if(rxFrame.data[7] == FrontDAQ_ID){
        
      } else if(rxFrame.data[7] == RearDAQ_ID){

      } else if(rxFrame.data[7] == RearDAQ_ID){

      } else {
        Serial.println("Unable to identify DAQ CAN frame");
      }
    } else if(rxFrame.identifier == DAQB_CAN_ID){
      if(rxFrame.data[7] == FrontDAQ_ID){
        
      } else if(rxFrame.data[7] == RearDAQ_ID){

      } else if(rxFrame.data[7] == RearDAQ_ID){

      } else {
        Serial.println("Unable to identify DAQ CAN frame");
      }
    } else if(rxFrame.identifier == PE6_CAN_ID){ // Voltage & ECT
      Serial.println("PE6");

      // Reconstruct data
      BattVolt = (float)(rxFrame.data[1] << 8 | rxFrame.data[0]) * 0.01;
      ECTVal = (float)(rxFrame.data[5] << 8 | rxFrame.data[4]) * 0.1;
      
    } else if(rxFrame.identifier == PE4_CAN_ID){ // Oil Pressure & Neutral

      OilP = ((uint16_t)(rxFrame.data[1]) << 8) | (uint16_t)(rxFrame.data[0]) < 32e3; // Less than 2.5V (digital hysteresis)
      neutral = ((uint16_t)(rxFrame.data[3]) << 8) | (uint16_t)(rxFrame.data[2]) > 32e3; // Greater than 2.5V (digital hysteresis)
      
    } else if(rxFrame.identifier == PE1_CAN_ID){ // RPM & TPS
      
      // Reconstruct data
      RPMVal = ((uint16_t)(rxFrame.data[1]) << 8) | (uint16_t)(rxFrame.data[0]);
      TPS = (float)(rxFrame.data[3] << 8 | rxFrame.data[2]) * 0.1;

    } else {
      //Serial.println("Error in identifying CAN message");
    }
  } else {
    //Serial.println("No CAN messages found");
  }


  // Gear back-calculation



  // Transmit Data to Dashboard
  uint8_t byteArrayBatt[] = {(uint8_t)((uint16_t)(BattVolt * 100) >> 8), (uint8_t)(BattVolt * 100)};
  writeSerialData(BATTERYVOLTS, byteArrayBatt);

  uint8_t byteArrayRPM[] = {(uint8_t)(RPMVal >> 8), (uint8_t)(RPMVal)};
  writeSerialData(RPM, byteArrayRPM);

  uint8_t byteArrayECT[] = {(uint8_t)((uint16_t)ECTVal * 10 >> 8), (uint8_t)(ECTVal)};
  writeSerialData(ECT, byteArrayECT);

  uint8_t byteArrayGear[] = {GearVal, 0};
  writeSerialData(GEAR, byteArrayGear);


  // Data logger
  if(collectingData){
    int len = snprintf(
      dataBuffer + datBufferPosition,
      BUFFER_SIZE - dataBufferPosition,
      "%lu,%.4f,%.4f,%.4f,%.4f,%.4f,%.2f,%.2f,%.2f,%.0f,%.4f,%.5f,%.5f,%.5f,%u,%lu\n",
      loopTime,
      FLSus,
      FRSus,
      RLSus,
      RRSus,
      SteeringAngle,
      FLSpeed,
      FRSpeed,
      RLSpeed,
      RRSpeed,
      RPMVal,
      ECT,
      
    );
  }

  // Prev values refresh
  prevDAQButtonState = DAQButtonState;
}


// Utility functions

unsigned long targetSerialTimeout = 0;

// Writes data to serial port, based on CFR protocol
void writeSerialData(dataType type, uint8_t data[2]){
  // Send the start byte to indicate the message has begun
  dashSerial.write(START_BYTE);

  targetSerialTimeout = millis() + serialWriteTimeout;
  while(!dashSerial.available()){
    if(millis() > targetSerialTimeout) return;
  }

  uint8_t readByte = dashSerial.read();
  if(readByte != ACK_BYTE) return;

  switch(type){
    case RPM:
    {
      dashSerial.write(RPM_ID);
      dashSerial.write(data[0]);
      dashSerial.write(data[1]);

      break;
    }

    case GEAR:
    {
      dashSerial.write(Gear_ID);
      dashSerial.write(data[0]);

      break;
    }

    case BATTERYVOLTS:
    {
      dashSerial.write(BattVolt_ID);
      dashSerial.write(data[0]);
      dashSerial.write(data[1]);

      break;
    }

    case ECT:
    {
      dashSerial.write(ECT_ID);
      dashSerial.write(data[0]);
      dashSerial.write(data[1]);

      break;
    }

    case SPEED:
    {
      dashSerial.write(Speed_ID);
      dashSerial.write(data[0]);
      dashSerial.write(data[1]);
      break;
    }

    case BUTTON:
    {
      dashSerial.write(Button_ID);

      break;
    }

    case DAQTOGGLE:
    {
      dashSerial.write(DAQStart_ID);

      break;
    }

    default:
    {
      Serial.println("error sending serial data");

      break;
    }
  }

  // Send the newline character to indicate the message has ended
  dashSerial.write(END_BYTE);
}

// Sends a full CAN bus message (8 bytes)
bool sendCANMessage(uint32_t identifier, uint8_t data[8]){
  CanFrame txFrame = {0};
  txFrame.identifier = identifier;
  txFrame.extd = 1; // Extended frame (29-bit address)

  txFrame.data_length_code = 8; // Number of bytes in message
  for(int i = 0; i < 8; i++){
    txFrame.data[i] = data[i];
  }

  return ESP32Can.writeFrame(txFrame);
}

// Set up SD card communications
void startSDCard(){

  if(sdCardInitialized){
    Serial.println("SD Card already initialized");
    return;
  }
  Serial.print("Initializing SD card...");

  // Set up SPI connections in accordance w/ESP32-WROOM devkit
  //        SCK  MISO MOSI SS
  SPI.begin(18,  19,  23,  5);

  // Init timeout logic
  unsigned long sdCardTimeoutTime = millis() + SD_Init_Timeout;
  while(!SD.begin()){
    if(millis() > sdCardTimeoutTime){
      Serial.println("SD Card failed to initialize");
      return;
    }
  }

  Serial.println("SD Card initialized successfully");
  sdCardInitialized = true;

  return;
}

// Start recording data to SD card
void startRecordingSDData() {

  // Block comms if SD card is not initialized
  if (!sdCardInitialized) {
    Serial.println("Recording blocked: SD not ready");
    return;
  }

  // Generate a new file name
  char filenameChars[24];
  unsigned int count = 0;
  while (true) {
    snprintf(filenameChars, sizeof(filenameChars), "DAQ%03u.csv", count);
    if (!SD.exists(filenameChars)) break;
    count++;
  }
  String filename = String(filenameChars);
  Serial.print("Creating ");
  Serial.println(filename);

  // Attempt to open the file for write
  dataFile = SD.open(filename.c_str(), FILE_WRITE);
  if (!dataFile) {
    Serial.println("File open FAILED");
    sdCardInitialized = false;
    return;
  }

  // Print header line
  dataBufferPosition = 0;
  dataFile.print("Time_us,");
  for(int i = 0; i < 22; i++){
    dataFile.print(sdDataHeaders[currentDAQProfile[i]]);
  }
  dataFile.println("");
  dataFile.flush();

  Serial.println("Recording STARTED");
  collectingData = true;

  return;
}

void stopRecordingSDData(){
  if (!collectingData) return;

  writeBufferToSD();
  //appendZerosToDataFile();

  if (dataFile) {
    dataFile.close();
  }

  collectingData = false;
  Serial.println("Recording STOPPED");
}

void writeBufferToSD() {
  if (dataFile && dataBufferPosition > 0) {
    dataFile.write(dataBuffer, dataBufferPosition);
    dataFile.flush();
    dataBufferPosition = 0;
  }
}

// ------------------------------------------------------------