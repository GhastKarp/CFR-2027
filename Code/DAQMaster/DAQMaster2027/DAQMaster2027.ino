#include <ESP32-TWAI-CAN.hpp>
#include <SoftwareSerial.h>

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


// Constant Value Assignments

const unsigned long button_Debounce_Millis = 50;
const unsigned long DAQ_Button_Hold_Millis = 1000;

uint8_t nullSetSerial[] = {0,0};
uint8_t nullSetCAN[] = {0,0,0,0,0,0,0,0};

const unsigned long serialWriteTimeout = 100; // ms

// -------------------


// CAN Settings

const uint32_t DATA_REQUEST_CAN_ID = 0x0FF00000; // CAN ID for DAQ Master's transmit request

const uint32_t DAQA_CAN_ID = 0x0CFFF000;         // CAN ID for DAQ Bus A
const uint32_t DAQB_CAN_ID = 0x0CFFF001;         // CAN ID for DAQ Bus B

const uint32_t PE6_CAN_ID = 0x0CFFF548;          // CAN ID for PE6
const uint32_t PE4_CAN_ID = 0x0CFFF348;          // CAN ID for PE4
const uint32_t PE1_CAN_ID = 0x0CFFD048;          // CAN ID for PE1

const int CAN_Bit_Rate = 500; // Mb/s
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



  // Pinmode Assignments
  pinMode(DAQ_BUTTON_PIN, INPUT);

  Serial.println("Setup Complete");
}



bool collectingData = false;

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
      // Update local variable
      collectingData = !collectingData;

      // Send DAQ toggle to CAN bus
      sendCANMessage(DATA_REQUEST_CAN_ID, nullSetCAN);

      // Send DAQ toggle message to dash
      writeSerialData(DAQTOGGLE, nullSetSerial);

    } else { // Standard Button Press
      // Send button press message to dash
      writeSerialData(BUTTON, nullSetSerial);
    }
  }


  // CAN receive logic
  if(ESP32Can.readFrame(rxFrame, CAN_RX_Timeout)){
    if(rxFrame.identifier == DAQA_CAN_ID){
      
    } else if(rxFrame.identifier == DAQB_CAN_ID){

    } else if(rxFrame.identifier == PE6_CAN_ID){ // Voltage & ECT
      Serial.println("PE6");

      // Reconstruct data
      float batteryVolt = (float)(rxFrame.data[1] << 8 | rxFrame.data[0]) * 0.01;
      float ectTemp = (float)(rxFrame.data[5] << 8 | rxFrame.data[4]) * 0.1;

      // Send to dash over serial comms
      uint8_t byteArrayBatt[] = {rxFrame.data[1], rxFrame.data[0]};
      writeSerialData(BATTERYVOLTS, byteArrayBatt);

      // Data logger
      if(collectingData){

      }
      
    } else if(rxFrame.identifier == PE4_CAN_ID){
      Serial.println("PE4");
    } else if(rxFrame.identifier == PE1_CAN_ID){ // RPM & TPS
      Serial.println("PE1");

      // Reconstruct data
      uint16_t rpm = ((uint16_t)(rxFrame.data[1]) << 8) | (uint16_t)(rxFrame.data[0]);
      float tps = (float)(rxFrame.data[3] << 8 | rxFrame.data[2]) * 0.1;

      // Send to dash over serial comms
      uint8_t byteArrayRPM[] = {rxFrame.data[1], rxFrame.data[0]};
      writeSerialData(RPM, byteArrayRPM);

      // Data logger
      if(collectingData){

      }

    } else {
      //Serial.println("Error in identifying CAN message");
    }
  } else {
    //Serial.println("No CAN messages found");
  }


  // Transmit RPM Logic
  uint16_t rpm = 5;
  uint8_t rpmData[] = {(uint8_t)(rpm>>8), (uint8_t)(rpm)};
  writeSerialData(RPM, rpmData);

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

// ------------------------------------------------------------