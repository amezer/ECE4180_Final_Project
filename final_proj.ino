//------------------------
// libraries
//------------------------
#include <Preferences.h>
#include <Adafruit_NeoPixel.h>
#include <esp_sleep.h>
#include <Wire.h>
#include "Adafruit_VL53L0X.h"
#include "Goldelox_Serial_4DLib.h"
#include "Goldelox_Const4D.h"
#include <WiFi.h>
#include <WebServer.h>
#include <math.h>
#include <ESP32Servo.h>

//------------------------
// pins
//------------------------
#define Tx 43
#define Rx 44
#define LCD_RST  6
#define pixelPin 1
#define forwardButtonPin 7
#define backwardButtonPin 36
#define enterButtonPin 37
#define buzzerPin 4
#define SDA 8
#define SCL 9
#define SERVO_PIN 5

//------------------------
// globals
//------------------------
Preferences prefs;
// default name
char robotUserName[32] = "User";

// servo task
TaskHandle_t servoTaskHandle = NULL;

enum ServoAction {
  SERVO_NONE,
  SERVO_NOD,
  SERVO_WIGGLE,
  SERVO_DROOP,
  SERVO_WAKE,
  SERVO_CENTER,
  SERVO_SHAKE,
  SERVO_LOOK_AROUND,
};

volatile ServoAction pendingServoAction = SERVO_NONE;

// ------------------------
// Wi-Fi / web server
// ------------------------
const char* AP_SSID = "RobotHelper";
const char* AP_PASS = "robot123";

WebServer server(80);

//------------------------
// macros/enums/variables
//------------------------
// the time it takes to go from any state to IDLE
#define IDLE_THRESHOLD  2000

// the time it takes to go from IDLE to SLEEP
#define NO_PERSON_TIMEOUT_MS 15000

// adjust this value based on
// how close you want to count as detected
#define PRESENCE_THRESHOLD_MM 600

//------------------------
// webpage variables
//------------------------
#define MAX_TASKS 10
#define MAX_TASK_LEN 64
struct Task {
  char text[MAX_TASK_LEN];
  bool done;
  int pomodoros;
};

Task tasks[MAX_TASKS];
int taskCount = 0;

// amount of tomatoes
int harvestPomodoros = 0;
unsigned long harvestEntryTime = 0;
// how long to show the harvest screen for
#define HARVEST_DISPLAY_MS 5000 

// start with no tasks selected
int activeTaskIndex = -1;
//------------------------
// state controls
//------------------------
enum RoboState {
  IDLE,
  SLEEP,
  HAPPY,
  INTERACTIVE,
  WELCOME,
  HARVEST,
};

RoboState currState = WELCOME;
unsigned long stateEntryTime = 0;

// ------------------------
// Threaded variables
// ------------------------
struct SharedTimerState {
  bool timerActive;
  unsigned long timerStartMs;
  unsigned long timerDurationMs;
  bool timerJustFinished;
  RoboState requestedState;
};

SharedTimerState timerState;
SemaphoreHandle_t stateMutex;

// ------------------------
// NeoPixels
// ------------------------
const int numPixels = 8;
Adafruit_NeoPixel pixels(numPixels, pixelPin, NEO_GRB + NEO_KHZ800);

uint8_t colorRGB[][3] = {
  {0, 0, 0},         // 0 OFF
  {255, 0, 0},       // 1 RED
  {0, 255, 0},       // 2 GREEN
  {0, 0, 255},       // 3 BLUE
  {255, 255, 0},     // 4 YELLOW
  {128, 0, 128},     // 5 PURPLE
  {0, 255, 255},     // 6 CYAN
  {255, 255, 255}    // 7 WHITE
};
const int NUM_COLORS = sizeof(colorRGB) / sizeof(colorRGB[0]);

uint16_t rainbowOffset = 0;

// ------------------------
// ToF
// ------------------------
unsigned long lastSeenTime = 0;

// ------------------------
// uLCD
// ------------------------
#define DisplaySerial Serial1
Goldelox_Serial_4DLib Display(&DisplaySerial);
const int SCREEN_W = 128;
const int SCREEN_H = 128;

int faceColors[] = { WHITE, RED, GREEN, BLUE, YELLOW, PURPLE, CYAN };
const int NUM_FACE_COLORS = sizeof(faceColors) / sizeof(faceColors[0]);

int previewColorIndex = 0;
int selectedColorIndex = 0;
int currentFaceColor = WHITE;

volatile bool forwardPressedFlag = false;
volatile bool backwardPressedFlag = false;
volatile bool enterPressedFlag = false;

bool lastForwardState  = HIGH;
bool lastBackwardState = HIGH;
bool lastEnterState    = HIGH;

// timer
int lastTimerDisplaySec = -1;
bool timerPieInitialized = false;
int lastPieAngle = -90;

// ------------------------
// time of flight
// ------------------------
Adafruit_VL53L0X vl53;

// ------------------------
// servo
// ------------------------
#define SERVO_STOP     90
#define SERVO_SLOW_CW  80   // slow clockwise
#define SERVO_FAST_CW  68   // fast clockwise  
#define SERVO_SLOW_CCW 105  // slow counter-clockwise
#define SERVO_FAST_CCW 110  // fast counter-clockwise
Servo headServo;

unsigned long lastLookAroundMs = 0;
// for looping the move
#define LOOK_AROUND_INTERVAL_MS 3000

// ------------------------
// buzzer
// ------------------------
// note frequencies
#define NOTE_C4  262
#define NOTE_D4  294
#define NOTE_E4  330
#define NOTE_F4  349
#define NOTE_G4  392
#define NOTE_A4  440
#define NOTE_B4  494
#define NOTE_C5  523
#define NOTE_D5  587
#define NOTE_E5  659
#define NOTE_G5  784
#define NOTE_REST 0

TaskHandle_t buzzerTaskHandle = NULL;

enum BuzzerAction {
  BUZZER_NONE,
  BUZZER_HAPPY,
  BUZZER_WELCOME,
  BUZZER_HARVEST,
  BUZZER_ALARM,
};

volatile BuzzerAction pendingBuzzerAction = BUZZER_NONE;

unsigned long lastHappySongMs = 0;
// for looping the tone for happy (every 4s)
#define HAPPY_SONG_INTERVAL_MS 1000

//------------------------
// Inturrpts functions
//------------------------
void IRAM_ATTR onForwardButton() {
  forwardPressedFlag = true;
}

void IRAM_ATTR onBackwardButton() {
  backwardPressedFlag = true;
}

void IRAM_ATTR onEnterButton() {
  enterPressedFlag = true;
}

//------------------------
// helper functions
//------------------------
void playNote(int freq, int durationMs) {
  if (freq == NOTE_REST) {
    noTone(buzzerPin);
  } else {
    tone(buzzerPin, freq, durationMs);
  }
  // add gap between notes
  delay(durationMs * 1.1);
}

/*
  Tones played when in state HAPPY
  This tone is looped
*/
void playHappySong() {
  playNote(NOTE_C4, 150);
  playNote(NOTE_E4, 150);
  playNote(NOTE_G4, 150);
  playNote(NOTE_C5, 300);
  playNote(NOTE_REST, 100);
  playNote(NOTE_G4, 150);
  playNote(NOTE_C5, 400);
  playNote(NOTE_G4, 150);
  playNote(NOTE_E4, 150);
}

/*
  Tones played when in state WELCOME
*/
void playWelcomeSong() {
  playNote(NOTE_C4, 100);
  playNote(NOTE_E4, 100);
  playNote(NOTE_G4, 100);
  playNote(NOTE_C5, 200);
  playNote(NOTE_REST, 80);
  playNote(NOTE_C5, 100);
  playNote(NOTE_E5, 300);
}

/*
  Tones played when in state HAPPY
*/
void playHarvestSong() {
  playNote(NOTE_G4, 100);
  playNote(NOTE_G4, 100);
  playNote(NOTE_A4, 100);
  playNote(NOTE_G4, 150);
  playNote(NOTE_REST, 50);
  playNote(NOTE_C5, 150);
  playNote(NOTE_B4, 300);
}

/*
  saves the selected color in non volatile memory
*/
void saveFavoriteColor() {
  prefs.begin("robot", false);
  prefs.putInt("favColor", selectedColorIndex);
  prefs.end();
}

/*
  loads the selected color from non volatile memory
*/
void loadFavoriteColor() {
  prefs.begin("robot", true);               // read-only
  selectedColorIndex = prefs.getInt("favColor", 0);  // default = 0
  prefs.end();

  if (selectedColorIndex < 0 || selectedColorIndex >= NUM_FACE_COLORS) {
    selectedColorIndex = 0;
  }

  previewColorIndex = selectedColorIndex;
  currentFaceColor = faceColors[selectedColorIndex];
}

/*
  saves the username in non volatile memory
*/
void saveUserName() {
  prefs.begin("robot", false);
  prefs.putString("userName", robotUserName);
  prefs.end();
}

/*
  loads the username from non volatile memory
*/
void loadUserName() {
  prefs.begin("robot", true);
  String name = prefs.getString("userName", "User");
  prefs.end();
  strncpy(robotUserName, name.c_str(), 31);
  robotUserName[31] = '\0';
}

/*
  saves tasks from website to non volatile memory
*/
void saveTasksToPrefs() {
  prefs.begin("tasks", false);
  prefs.putInt("count", taskCount);
  for (int i = 0; i < taskCount; i++) {
    String keyText = "t" + String(i) + "txt";
    String keyDone = "t" + String(i) + "don";
    String keyPomo = "t" + String(i) + "pom";
    
    prefs.putString(keyText.c_str(), tasks[i].text);
    prefs.putBool(keyDone.c_str(), tasks[i].done);
    prefs.putInt(keyPomo.c_str(), tasks[i].pomodoros);
  }
  prefs.end();
}

/*
  loads the tasks from non volatile memory
*/
void loadTasksFromPrefs() {
  prefs.begin("tasks", true);
  taskCount = prefs.getInt("count", 0);
  if (taskCount > MAX_TASKS) taskCount = 0;
  for (int i = 0; i < taskCount; i++) {
    String keyText = "t" + String(i) + "txt";
    String keyDone = "t" + String(i) + "don";
    String keyPomo = "t" + String(i) + "pom";
    String txt = prefs.getString(keyText.c_str(), "");

    strncpy(tasks[i].text, txt.c_str(), MAX_TASK_LEN - 1);
    
    tasks[i].text[MAX_TASK_LEN - 1] = '\0';
    tasks[i].done = prefs.getBool(keyDone.c_str(), false);
    tasks[i].pomodoros = prefs.getInt(keyPomo.c_str(), 0);
  }
  prefs.end();
}

/*
  converts RoboState to string
  helper funtion for debugging
*/
const char* stateToString(RoboState state) {
  switch (state) {
    case IDLE:        return "IDLE";
    case SLEEP:       return "SLEEP";
    case HAPPY:       return "HAPPY";
    case INTERACTIVE: return "INTERACTIVE";
    case WELCOME:     return "WELCOME";
    case HARVEST:     return "HARVEST";
    default:          return "UNKNOWN";
  }
}

/*
  controls behavior on entering state
  queues up buzzer or servo actions 
  and resets necessary variables for looping
*/
void enterState(RoboState newState) {
  Serial.print("State change: ");
  Serial.print(stateToString(currState));
  Serial.print(" -> ");
  Serial.println(stateToString(newState));

  switch (newState) {
    case WELCOME:
      pendingServoAction = SERVO_WIGGLE;
      pendingBuzzerAction = BUZZER_WELCOME;
      break;
    case HAPPY:
      pendingServoAction = SERVO_NOD;
      pendingBuzzerAction = BUZZER_HAPPY;
      // reset timer
      lastHappySongMs = millis();
      break;
    case HARVEST:
      pendingBuzzerAction = BUZZER_HARVEST;
      break;
    case SLEEP:       pendingServoAction = SERVO_DROOP;  break;
    case INTERACTIVE:
      pendingServoAction = SERVO_LOOK_AROUND;
      timerPieInitialized = false;
      lastPieAngle = -90;
      // reset timer
      lastLookAroundMs = millis();
      break;
    case IDLE:
      if (currState == SLEEP) pendingServoAction = SERVO_WAKE;
      else                    pendingServoAction = SERVO_CENTER;
      break;
    default:
      pendingServoAction = SERVO_CENTER;
      break;
  }

  currState = newState;
  stateEntryTime = millis();
  xSemaphoreTake(stateMutex, portMAX_DELAY);
  timerState.requestedState = newState;
  xSemaphoreGive(stateMutex);
}

/*
  helper function for converting color index to pixel colors
*/
uint32_t getColorByIndex(int idx) {
  if (idx < 0 || idx >= NUM_COLORS) idx = 0;
  return pixels.Color(colorRGB[idx][0], colorRGB[idx][1], colorRGB[idx][2]);
}

/*
  fills all NeoPixels with the selected color
*/
void fillPixels(int idx) {
  uint32_t c = getColorByIndex(idx);
  for (int i = 0; i < numPixels; i++) {
    pixels.setPixelColor(i, c);
  }
  pixels.show();
}

/*
  sets individual NeoPixel with respective color to make rainbow
  takes in offset, updated in loop for animation
*/
void setRainbowStripAnimated(uint16_t offset) {
  for (int i = 0; i < numPixels; i++) {
    uint16_t hue = offset + (i * 65536L / numPixels);
    pixels.setPixelColor(i, pixels.ColorHSV(hue, 255, 180));
  }
  pixels.show();
}

/*
  turns off WiFi, servo, and NeoPixel
*/
void prepareForSleep() {
  // turn off NeoPixels
  pixels.clear();
  pixels.show();
  
  // turn off servo
  headServo.detach();

  // turn off wifi
  WiFi.mode(WIFI_OFF);
}

/*
  enters esp light sleep mode
*/
void enterSleepMode() {
  prepareForSleep();
  esp_sleep_enable_timer_wakeup(500000);
  esp_light_sleep_start();
}

/*
  sets servo to stop
*/
void servoCenter() {
  headServo.write(SERVO_STOP);
}

/*
  controls servo to nod
  triggered in HAPPY state
*/
void servoNod() {
  // spin one way briefly then back
  headServo.write(SERVO_SLOW_CW);
  delay(300);
  headServo.write(SERVO_STOP);
  delay(100);
  headServo.write(SERVO_SLOW_CCW);
  delay(600);
  headServo.write(SERVO_STOP);
  delay(100);
  headServo.write(SERVO_SLOW_CW);
  delay(300);
  headServo.write(SERVO_STOP);
}

/*
  controls servo to wiggle
  triggered in WELCOME state
*/
void servoWiggle() {
  for (int i = 0; i < 3; i++) {
    headServo.write(SERVO_FAST_CW);
    delay(200);
    headServo.write(SERVO_FAST_CCW);
    delay(400);
    headServo.write(SERVO_FAST_CW);
    delay(200);
  }
  headServo.write(SERVO_FAST_CCW);
  delay(200);
  headServo.write(SERVO_STOP);
}

/*
  controls servo to look around
  triggered in INTERACTIVE state
*/
void servoLookAround() {
  headServo.write(SERVO_SLOW_CW);
  delay(600);
  headServo.write(SERVO_STOP);
  delay(200);
  headServo.write(SERVO_SLOW_CCW);
  delay(600);
  headServo.write(SERVO_STOP);
}

/*
  controls servo to shake
  triggered when timer elapsed
*/
void servoShake() {
  for (int i = 0; i < 5; i++) {
    headServo.write(SERVO_FAST_CW);
    delay(100);
    headServo.write(SERVO_FAST_CCW);
    delay(100);
  }
  headServo.write(SERVO_STOP);
}

/*
  returns data read from Time of Flight sensor in mm
*/
double readDistanceMm() {
  VL53L0X_RangingMeasurementData_t measure;
  vl53.rangingTest(&measure, false);

  if (measure.RangeStatus == 4 || measure.RangeMilliMeter == 8191) return -1;
  return measure.RangeMilliMeter;
}

/*
  returns true if distance read is less than PRESENCE_THRESHOLD_MM
*/
bool isPersonNearby() {
  double distanceMm = readDistanceMm();
  Serial.println(distanceMm);

  if (distanceMm <= 0) return false;
  return distanceMm < PRESENCE_THRESHOLD_MM;
}

/*
  resets uLCD
*/
void resetULCD() {
  pinMode(LCD_RST, OUTPUT);
  digitalWrite(LCD_RST, LOW);
  delay(100);
  digitalWrite(LCD_RST, HIGH);
  delay(3000);
}
/*
  draws respective faces with the color passed in
*/
void drawHappyFace(int color) {
  int cx = SCREEN_W / 2;
  int cy = SCREEN_H / 2;

  Display.gfx_Cls();

  // eyes
  Display.gfx_CircleFilled(cx - 14, cy - 10, 5, color);
  Display.gfx_CircleFilled(cx + 14, cy - 10, 5, color);

  // smile
  Display.gfx_Line(cx - 14, cy + 10, cx - 8,  cy + 16, color);
  Display.gfx_Line(cx - 8,  cy + 16, cx,      cy + 18, color);
  Display.gfx_Line(cx,      cy + 18, cx + 8,  cy + 16, color);
  Display.gfx_Line(cx + 8,  cy + 16, cx + 14, cy + 10, color);
}

void drawIdleFace(int color) {
  int cx = SCREEN_W / 2;
  int cy = SCREEN_H / 2;

  Display.gfx_Cls();

  // eyes
  Display.gfx_CircleFilled(cx - 14, cy - 10, 5, color);
  Display.gfx_CircleFilled(cx + 14, cy - 10, 5, color);

  // neutral mouth as filled rectangle
  Display.gfx_RectangleFilled(cx - 12, cy + 13, cx + 12, cy + 15, color);
}

void drawSleepFace(int color) {
  int cx = SCREEN_W / 2;
  int cy = SCREEN_H / 2;

  Display.gfx_Cls();

  Display.gfx_RectangleFilled(cx - 20, cy - 11, cx - 8, cy - 9, color);
  Display.gfx_RectangleFilled(cx + 8,  cy - 11, cx + 20, cy - 9, color);

  Display.gfx_RectangleFilled(cx - 8, cy + 14, cx + 8, cy + 16, color);
}

void drawWelcomeFace(int color) {
  int cx = SCREEN_W / 2;
  int cy = 75;

  Display.gfx_Cls();
  Display.txt_FGcolour(color);
  Display.txt_BGcolour(BLACK);

  Display.txt_FontID(2);
  Display.txt_Width(2);
  Display.txt_Height(2);
  Display.gfx_MoveTo(5, 5);
  Display.print("Hi, ");
  Display.print(robotUserName);
  Display.print("!");

  Display.gfx_CircleFilled(cx - 14, cy - 10, 7, color);
  Display.gfx_CircleFilled(cx + 14, cy - 10, 7, color);

  Display.gfx_Line(cx - 18, cy + 8,  cx - 10, cy + 18, color);
  Display.gfx_Line(cx - 10, cy + 18, cx,      cy + 22, color);
  Display.gfx_Line(cx,      cy + 22, cx + 10, cy + 18, color);
  Display.gfx_Line(cx + 10, cy + 18, cx + 18, cy + 8,  color);
}

void drawHarvestFace(int color, int pomodoros) {
  int cx = SCREEN_W / 2;
  int cy = SCREEN_H / 2 + 8;

  Display.gfx_Cls();

  // stem
  Display.gfx_Line(cx,     cy - 26, cx,     cy - 36, color);
  Display.gfx_Line(cx,     cy - 32, cx - 6, cy - 38, color);
  Display.gfx_Line(cx,     cy - 32, cx + 6, cy - 38, color);

  // tomato body
  Display.gfx_CircleFilled(cx,      cy,      20, color);
  Display.gfx_CircleFilled(cx - 12, cy,      16, color);
  Display.gfx_CircleFilled(cx + 12, cy,      16, color);
  Display.gfx_CircleFilled(cx - 6,  cy - 6,  14, color);
  Display.gfx_CircleFilled(cx + 6,  cy - 6,  14, color);
  Display.gfx_CircleFilled(cx,      cy + 8,  14, color);
  Display.gfx_CircleFilled(cx - 8,  cy + 6,  10, color);
  Display.gfx_CircleFilled(cx + 8,  cy + 6,  10, color);

  // number of tomatoes on this task
  int textColor = (selectedColorIndex == 3 || selectedColorIndex == 5) ? WHITE : BLACK;
  Display.txt_FGcolour(textColor);
  Display.txt_BGcolour(color);
  Display.txt_FontID(2);
  Display.txt_Width(2);
  Display.txt_Height(2);

  if (pomodoros < 10) {
    Display.gfx_MoveTo(cx - 8, cy - 10);
  } else {
    Display.gfx_MoveTo(cx - 16, cy - 10);
  }
  Display.print(pomodoros);
}

/*
  sets current face color to selected color index
*/
void updateFaceColor() {
  currentFaceColor = faceColors[selectedColorIndex];
}

/*
  displays different faces based on current state
*/
void drawCurrentFace() {
  switch (currState) {
    case WELCOME:
      drawWelcomeFace(currentFaceColor);
      break;
    case HAPPY:
      drawHappyFace(currentFaceColor);
      break;
    case IDLE:
      drawIdleFace(currentFaceColor);
      break;
    case SLEEP:
      drawSleepFace(currentFaceColor);
      break;
    case HARVEST:
      drawHarvestFace(currentFaceColor, harvestPomodoros);
      break;
    default:
      break;
  }
}

/*
  updates selected color index based on buttons pressed
*/
void updateColorSelection() {
  if (forwardPressedFlag) {
    forwardPressedFlag = false;

    previewColorIndex = (previewColorIndex + 1) % NUM_FACE_COLORS;

    Serial.print("Preview color index: ");
    Serial.println(previewColorIndex);

    delay(150);
  }

  if (backwardPressedFlag) {
    backwardPressedFlag = false;

    previewColorIndex = (previewColorIndex - 1 + NUM_FACE_COLORS) % NUM_FACE_COLORS;

    Serial.print("Preview color index: ");
    Serial.println(previewColorIndex);

    delay(150);
  }

  if (enterPressedFlag) {
    enterPressedFlag = false;

    selectedColorIndex = previewColorIndex;

    Serial.print("Selected color index: ");
    Serial.println(selectedColorIndex);

    xSemaphoreTake(stateMutex, portMAX_DELAY);
    currentFaceColor = faceColors[selectedColorIndex];
    timerState.requestedState = currState;
    xSemaphoreGive(stateMutex);

    saveFavoriteColor();
    delay(150);
  }
}

/*
  draws a circle to indicate the begining stage of timer
*/
void startTimerPie(int color) {
  int cx = SCREEN_W / 2;
  int cy = SCREEN_H / 2;
  int r  = 30;

  Display.gfx_Cls();
  Display.gfx_Circle(cx, cy, r, color);

  timerPieInitialized = true;
  lastPieAngle = -90;
}

/*
  draws the timer pie based on the remaining ms
*/
void drawTimerPie(unsigned long remainingMs, unsigned long totalMs, int color) {
  int cx = SCREEN_W / 2;
  int cy = SCREEN_H / 2;
  int r  = 30;

  if (totalMs == 0) return;

  if (!timerPieInitialized) {
    startTimerPie(color);
  }

  // progress grows from 0 to 1 as time passes
  float progress = 1.0f - ((float)remainingMs / (float)totalMs);
  if (progress < 0) progress = 0;
  if (progress > 1) progress = 1;

  int endAngle = (int)(-90.0f + 360.0f * progress);

  // only draw the NEW slice
  for (int angle = lastPieAngle + 1; angle <= endAngle; angle++) {
    float rad = angle * PI / 180.0f;
    int x = cx + (int)(r * cos(rad));
    int y = cy + (int)(r * sin(rad));
    Display.gfx_Line(cx, cy, x, y, color);
  }

  lastPieAngle = endAngle;
}

/*
  makes the buzzer beep
*/
void buzzAlarm() {
  // Simple beep pattern
  for (int i = 0; i < 5; i++) {
    tone(buzzerPin, 2000, 200);
    delay(300);
  }
  noTone(buzzerPin);
}

/*
  converts selected color index to CSS colors
*/
const char* indexToCSSColor(int idx) {
  switch (idx) {
    case 0: return "#C7C4BD"; // WHITE
    case 1: return "#c1121f"; // RED
    case 2: return "#9DAE72"; // GREEN
    case 3: return "#003057"; // BLUE
    case 4: return "#B3A369"; // YELLOW
    case 5: return "#501390"; // PURPLE
    case 6: return "#8ADEDE"; // CYAN
    default: return "#ffffff";
  }
}

// the webpage HTML with css
String makePage() {
  String accentColor = indexToCSSColor(selectedColorIndex);

  // pick black or white text depending on brightness of accent
  // yellow/white/cyan need dark text, others need light
  String textOnAccent = "#ffffff";
  if (selectedColorIndex == 0 || selectedColorIndex == 4 || selectedColorIndex == 6) {
    textOnAccent = "#333333";
  }

  String page = R"rawliteral(
    <!DOCTYPE html>
    <html>
    <head>
      <meta charset="UTF-8">
      <meta name="viewport" content="width=device-width, initial-scale=1">
      <title>Robot Helper</title>
      <style>
        :root {
          --accent: )rawliteral" + accentColor + R"rawliteral(;
          --accent-text: )rawliteral" + textOnAccent + R"rawliteral(;
          --accent-light: color-mix(in srgb, var(--accent) 15%, white);
        }
        body { font-family: Arial, sans-serif; margin: 24px; max-width: 500px; background: #f4f4f4;}
        h2 { color: var(--accent); margin-bottom: 16px; }
        h3 { color: var(--accent); margin: 20px 0 10px; border-bottom: 2px solid var(--accent); padding-bottom: 4px; }
        input[type=number], input[type=text] { font-size: 16px; padding: 8px; width: 100%; box-sizing: border-box; margin: 6px 0; border: 1.5px solid var(--accent); border-radius: 6px; outline: none; }
        input:focus { box-shadow: 0 0 0 3px var(--accent-light); }
        button { font-size: 16px; padding: 10px 16px; margin: 4px 0; cursor: pointer; background: var(--accent); color: var(--accent-text); border: none; border-radius: 6px; }
        button:hover { opacity: 0.85; }
        #status { color: #666; margin-bottom: 12px; }
        .todo-row { display: flex; align-items: center; gap: 8px; padding: 8px 0; border-bottom: 1px solid var(--accent-light); }
        .todo-row:last-child { border-bottom: none; }
        .todo-label { flex: 1; font-size: 15px; }
        .todo-label.done { text-decoration: line-through; color: #aaa; }
        .todo-delete { background: none; border: none; font-size: 16px; cursor: pointer; color: #aaa; }
        .todo-delete:hover { color: var(--accent); }
        input[type=checkbox] { accent-color: var(--accent); width: 16px; height: 16px; cursor: pointer; }
        .add-row { display: flex; gap: 8px; margin-top: 10px; }
        .add-row input { flex: 1; margin: 0; }
        .add-row button { margin: 0; }
        .pomo { font-size: 12px; }
      </style>
    </head>
    <body>
  )rawliteral";

  page += "<h2>Welcome, " + String(robotUserName) + "!</h2>";

  page += R"rawliteral(
    <details style="margin-top:16px;">
      <summary style="cursor:pointer;color:var(--accent);font-size:15px;font-weight:500;padding:4px 0;list-style:none;">
        &#9881; Settings
      </summary>
      <div style="margin-top:10px;padding:12px;background:#fff;border-radius:8px;border:1px solid #eee;">
        <label style="font-size:13px;color:#888;">Your name</label>
        <div style="display:flex;gap:8px;margin-top:4px;">
          <input type="text" id="user-name" placeholder="Enter your name..." maxlength="31">
          <button onclick="saveName()" style="white-space:nowrap;">Save</button>
        </div>
        <p id="name-status" style="font-size:13px;color:#888;margin-top:4px;"></p>
      </div>
    </details>
  )rawliteral";
  
  page += R"rawliteral(
      <h3>Timer</h3>
      <p id="status">Loading...</p>
      <input type="number" id="seconds" min="1" placeholder="Seconds">
      <select id="task-select" style="width:100%;font-size:15px;padding:8px;margin:6px 0;border:1.5px solid var(--accent);border-radius:6px;background:#fff;">
        <option value="-1">No task (plain timer)</option>
      
      </select>
        <button onclick="startTimer()" style="flex:1;">Start</button>
        <button onclick="cancelTimer()" style="flex:1;">Cancel</button>
      </div>

      <h3>Tasks <span id="task-count" style="font-size:13px;color:#888;font-weight:normal;"></span></h3>
      <div id="todo-list"></div>
      <div class="add-row">
        <input type="text" id="new-task" placeholder="Add a task..." onkeydown="if(event.key==='Enter')addTask()">
        <button onclick="addTask()">Add</button>
      </div>

      <script>
        async function loadTasks() {
          const r = await fetch('/tasks');
          return await r.json();
        }

        async function renderTasks() {
          const tasks = await loadTasks();
          const list = document.getElementById('todo-list');
          const count = document.getElementById('task-count');
          const done = tasks.filter(t => t.done).length;
          count.textContent = done + '/' + tasks.length + ' done';

          // update task dropdown
          const select = document.getElementById('task-select');
          const currentVal = select.value;  // preserve selection
          select.innerHTML = '<option value="-1">No task (plain timer)</option>';
          tasks.forEach((t, i) => {
            if (!t.done) {  // only show incomplete tasks
              const opt = document.createElement('option');
              opt.value = i;
              opt.textContent = t.text;
              select.appendChild(opt);
            }
          });
          select.value = currentVal;  // restore selection if still valid

          if (tasks.length === 0) {
            list.innerHTML = '<p style="font-size:14px;color:#999;padding:8px 0;">No tasks yet</p>';
            return;
          }

          list.innerHTML = tasks.map((t, i) => `
            <div class="todo-row">
              <input type="checkbox" ${t.done ? 'checked' : ''} onchange="toggleTask(${i}, ${t.done})">
              <span class="todo-label ${t.done ? 'done' : ''}">${t.text}</span>
              <span class="pomo">${'🍅'.repeat(t.pomodoros)}</span>
              <button class="todo-delete" onclick="deleteTask(${i})">&#x2715;</button>
            </div>
          `).join('');
        }

        async function addTask() {
          const input = document.getElementById('new-task');
          const text = input.value.trim();
          if (!text) return;
          await fetch('/tasks/add?text=' + encodeURIComponent(text));
          input.value = '';
          renderTasks();
        }

        async function toggleTask(i, currentDone) {
          await fetch('/tasks/update?index=' + i + '&done=' + (!currentDone));
          renderTasks();
        }

        async function deleteTask(i) {
          await fetch('/tasks/delete?index=' + i);
          renderTasks();
        }

        async function startTimer() {
          const sec = parseInt(document.getElementById('seconds').value);
          if (!sec || sec <= 0) return;

          // check if user selected a specific task, else -1
          const taskSelect = document.getElementById('task-select');
          const taskIndex = taskSelect ? parseInt(taskSelect.value) : -1;

          await fetch('/set?seconds=' + sec + '&taskIndex=' + taskIndex);
        }

        async function cancelTimer() {
          await fetch('/cancel');
        }

        let wasTimerActive = false;
        let lastState = '';

        async function updateStatus() {
          try {
            const r = await fetch('/status');
            const d = await r.json();
            const el = document.getElementById('status');

            if (d.timerActive) {
              el.textContent = 'Timer running — ' + d.remainingSec + 's remaining';
              el.style.color = 'var(--accent)';
              wasTimerActive = true;
            } else {
              el.textContent = 'No active timer';
              el.style.color = '#666';
            }

            if (wasTimerActive && (d.state === 'HARVEST' || (!d.timerActive && lastState === 'INTERACTIVE'))) {
              wasTimerActive = false;
              renderTasks();
            }

            lastState = d.state;

          } catch {
            document.getElementById('status').textContent = 'Robot offline';
          }
        }

        async function loadName() {
          const r = await fetch('/name');
          const d = await r.json();
          document.getElementById('user-name').value = d.name;
        }

        async function saveName() {
          const name = document.getElementById('user-name').value.trim();
          if (!name) return;
          await fetch('/name/set?name=' + encodeURIComponent(name));
          document.getElementById('name-status').textContent = 'Saved!';
          setTimeout(() => document.getElementById('name-status').textContent = '', 2000);
        }

        loadName();
        renderTasks();
        updateStatus();
        setInterval(updateStatus, 1000);
      </script>
    </body>
    </html>
  )rawliteral";

  return page;
}

// ------------------------
// Web handlers
// ------------------------
void handleRoot() {
  server.send(200, "text/html; charset=utf-8", makePage());
}

// ------------------------
// Web handlers: name
// ------------------------
void handleGetName() {
  String json = "{\"name\":\"" + String(robotUserName) + "\"}";
  server.send(200, "application/json", json);
}

void handleSetName() {
  if (!server.hasArg("name")) {
    server.send(400, "text/plain", "Missing name");
    return;
  }
  String name = server.arg("name");
  name.trim();
  if (name.length() == 0) {
    server.send(400, "text/plain", "Name cannot be empty");
    return;
  }
  strncpy(robotUserName, name.c_str(), 31);
  robotUserName[31] = '\0';
  saveUserName();
  server.send(200, "text/plain", "OK");
}

// ------------------------
// Web handlers: timers
// ------------------------
void handleSetTimer() {
  if (!server.hasArg("seconds")) {
    server.send(400, "text/plain", "Missing 'seconds' parameter");
    return;
  }

  int seconds = server.arg("seconds").toInt();
  if (seconds <= 0) {
    server.send(400, "text/plain", "Timer must be > 0");
    return;
  }

  // store which task this timer is for
  if (server.hasArg("taskIndex")) {
    activeTaskIndex = server.arg("taskIndex").toInt();
  } else {
    activeTaskIndex = -1;
  }

  xSemaphoreTake(stateMutex, portMAX_DELAY);
  timerState.timerDurationMs = (unsigned long)seconds * 1000UL;
  timerState.timerStartMs = millis();
  timerState.timerActive = true;
  timerState.timerJustFinished = false;
  xSemaphoreGive(stateMutex);

  timerPieInitialized = false;
  lastPieAngle = -90;
  enterState(INTERACTIVE);

  server.sendHeader("Location", "/");
  server.send(303);
}

void handleCancelTimer() {
  xSemaphoreTake(stateMutex, portMAX_DELAY);
  timerState.timerActive = false;
  timerState.timerJustFinished = false;
  timerState.requestedState = IDLE;
  xSemaphoreGive(stateMutex);

  timerPieInitialized = false;
  lastPieAngle = -90;

  server.sendHeader("Location", "/");
  server.send(303);
}

void handleStatus() {
  bool active;
  unsigned long startMs;
  unsigned long durationMs;

  xSemaphoreTake(stateMutex, portMAX_DELAY);
  active = timerState.timerActive;
  startMs = timerState.timerStartMs;
  durationMs = timerState.timerDurationMs;
  xSemaphoreGive(stateMutex);

  unsigned long remainingSec = 0;
  if (active) {
    unsigned long elapsed = millis() - startMs;
    unsigned long remainingMs = (elapsed >= durationMs) ? 0 : (durationMs - elapsed);
    remainingSec = (remainingMs + 999) / 1000;
  }

  String json = "{";
  json += "\"timerActive\":";
  json += (active ? "true" : "false");
  json += ",\"remainingSec\":";
  json += String(remainingSec);
  json += ",\"state\":\"";
  json += stateToString(currState);
  json += "\"}";

  server.send(200, "application/json", json);
}

// ------------------------
// Web handlers: tasks
// ------------------------
void handleGetTasks() {
  String json = "[";
  for (int i = 0; i < taskCount; i++) {
    if (i > 0) json += ",";
    json += "{\"text\":\"" + String(tasks[i].text) + "\",";
    json += "\"done\":" + String(tasks[i].done ? "true" : "false") + ",";
    json += "\"pomodoros\":" + String(tasks[i].pomodoros) + "}";
  }
  json += "]";
  server.send(200, "application/json", json);
}

void handleAddTask() {
  if (!server.hasArg("text") || taskCount >= MAX_TASKS) {
    server.send(400, "text/plain", "Bad request");
    return;
  }
  String text = server.arg("text");
  strncpy(tasks[taskCount].text, text.c_str(), MAX_TASK_LEN - 1);
  tasks[taskCount].text[MAX_TASK_LEN - 1] = '\0';
  tasks[taskCount].done = false;
  tasks[taskCount].pomodoros = 0;
  taskCount++;
  saveTasksToPrefs();
  server.send(200, "text/plain", "OK");
}

void handleUpdateTask() {
  if (!server.hasArg("index")) {
    server.send(400, "text/plain", "Missing index");
    return;
  }
  int idx = server.arg("index").toInt();
  if (idx < 0 || idx >= taskCount) {
    server.send(400, "text/plain", "Bad index");
    return;
  }
  if (server.hasArg("done")) {
    tasks[idx].done = server.arg("done") == "true";
  }
  if (server.hasArg("pomodoros")) {
    tasks[idx].pomodoros = server.arg("pomodoros").toInt();
  }
  saveTasksToPrefs();
  server.send(200, "text/plain", "OK");
}

void handleDeleteTask() {
  if (!server.hasArg("index")) {
    server.send(400, "text/plain", "Missing index");
    return;
  }
  int idx = server.arg("index").toInt();
  if (idx < 0 || idx >= taskCount) {
    server.send(400, "text/plain", "Bad index");
    return;
  }
  // shift tasks down
  for (int i = idx; i < taskCount - 1; i++) {
    tasks[i] = tasks[i + 1];
  }
  taskCount--;
  saveTasksToPrefs();
  server.send(200, "text/plain", "OK");
}

//------------------------
// state control logic
//------------------------
void updateStateMachine(bool personPresent) {
  unsigned long now = millis();

  switch (currState) {
    case WELCOME: {
      if (now - stateEntryTime > IDLE_THRESHOLD) {
        enterState(IDLE);
      }
      break;
    }
    case IDLE:
      if (personPresent) {
        enterState(HAPPY);
      } else if (now - lastSeenTime > NO_PERSON_TIMEOUT_MS) {
        enterState(SLEEP);
      }
      break;

    case HAPPY:
      if (!personPresent && (now - stateEntryTime > IDLE_THRESHOLD)) {
        enterState(IDLE);
      } 
      break;

    case INTERACTIVE: {
      bool timerStillActive = false;

      xSemaphoreTake(stateMutex, portMAX_DELAY);
      timerStillActive = timerState.timerActive;
      xSemaphoreGive(stateMutex);

      if (!timerStillActive) {
        lastTimerDisplaySec = -1;
        timerPieInitialized = false;
        lastPieAngle = -90;
        enterState(IDLE);
      }
      break;
    }
    case HARVEST: {
      unsigned long now2 = millis();
      if (now2 - harvestEntryTime > HARVEST_DISPLAY_MS) {
        enterState(IDLE);
      }
      break;
    }
    case SLEEP:
      fillPixels(0);
      enterSleepMode();

      if (isPersonNearby()) {
        headServo.attach(SERVO_PIN);
        Serial.begin(115200);
        delay(100);
        Serial.println("Woke from sleep, restarting WiFi...");

        // restart wifi
        WiFi.mode(WIFI_AP_STA);
        delay(500);
        WiFi.mode(WIFI_AP);
        delay(500);
        bool ok = WiFi.softAP(AP_SSID, AP_PASS);
        delay(500);
        if (!ok) {
          Serial.println("Failed to restart SoftAP");
        }
        WiFi.setTxPower(WIFI_POWER_8_5dBm);
        Serial.print("AP IP after wake: ");
        Serial.println(WiFi.softAPIP());
        
        lastSeenTime = millis();
        enterState(IDLE);
      }
      break;

    default:
      break;
  }
}

//------------------------
// Threaded tasks
//------------------------
TaskHandle_t wifiTaskHandle = NULL;
TaskHandle_t displayTaskHandle = NULL;

void wifiTask(void *pvParameters) {
  for (;;) {
    server.handleClient();

    xSemaphoreTake(stateMutex, portMAX_DELAY);
    if (timerState.timerActive) {
      unsigned long now = millis();
      if (now - timerState.timerStartMs >= timerState.timerDurationMs) {
        timerState.timerActive = false;
        timerState.timerJustFinished = true;
        timerState.requestedState = IDLE;   // or HAPPY
      }
    }
    xSemaphoreGive(stateMutex);

    vTaskDelay(pdMS_TO_TICKS(10));
  }
}

void displayTask(void *pvParameters) {
  int lastDisplayedSec = -1;
  RoboState lastState = IDLE;
  int lastDisplayedColor = currentFaceColor;
  uint16_t localRainbowOffset = 0;  // add this

  for (;;) {
    bool timerActiveLocal;
    bool timerFinishedLocal;
    unsigned long timerStartLocal;
    unsigned long timerDurationLocal;
    RoboState requestedStateLocal;
    int currentFaceColorLocal;

    xSemaphoreTake(stateMutex, portMAX_DELAY);
    timerActiveLocal      = timerState.timerActive;
    timerFinishedLocal    = timerState.timerJustFinished;
    timerStartLocal       = timerState.timerStartMs;
    timerDurationLocal    = timerState.timerDurationMs;
    requestedStateLocal   = timerState.requestedState;
    currentFaceColorLocal = currentFaceColor;
    xSemaphoreGive(stateMutex);

    bool stateChanged = (requestedStateLocal != lastState);
    bool colorChanged = (currentFaceColorLocal != lastDisplayedColor);

    if (stateChanged || colorChanged) {
      lastState = requestedStateLocal;
      lastDisplayedColor = currentFaceColorLocal;
      lastDisplayedSec = -1;
      currState = requestedStateLocal;

      // clear pixels on any state change to ensure correctness
      pixels.clear();
      pixels.show();

      switch (requestedStateLocal) {
        case WELCOME:
        case HAPPY:
        case IDLE:
        case SLEEP:
        case HARVEST:
          drawCurrentFace();
          break;
        case INTERACTIVE:
          break;
      }
    }

    unsigned long nowMs = millis();

    // loop look around servo move
    if (currState == INTERACTIVE && timerActiveLocal) {
      unsigned long elapsed = millis() - timerStartLocal;
      unsigned long remainingMs = (elapsed >= timerDurationLocal) ? 0 : (timerDurationLocal - elapsed);
      drawTimerPie(remainingMs, timerDurationLocal, currentFaceColorLocal);

      if (pendingServoAction == SERVO_NONE && nowMs - lastLookAroundMs > LOOK_AROUND_INTERVAL_MS) {
        lastLookAroundMs = nowMs;
        pendingServoAction = SERVO_LOOK_AROUND;
      }
    }

    // loop tone in HAPPY
    if (currState == HAPPY) {
      if (pendingBuzzerAction == BUZZER_NONE && nowMs - lastHappySongMs > HAPPY_SONG_INTERVAL_MS) {
        lastHappySongMs = nowMs;
        pendingBuzzerAction = BUZZER_HAPPY;
      }
    }

    if (currState == HAPPY || currState == WELCOME) {
      for (int i = 0; i < numPixels; i++) {
        uint16_t hue = localRainbowOffset + (i * 65536L / numPixels);
        uint32_t color = pixels.ColorHSV(hue, 255, 100);
        pixels.setPixelColor(i, color);
      }
      pixels.show();
      localRainbowOffset += 512;
    }

    if (currState == IDLE) {
      fillPixels(selectedColorIndex);
    } else if (currState == INTERACTIVE) {
      fillPixels(5);
    } else if (currState == SLEEP) {
      pixels.clear();
      pixels.show();
    }

    if (currState == INTERACTIVE && timerActiveLocal) {
      unsigned long elapsed = millis() - timerStartLocal;
      unsigned long remainingMs = (elapsed >= timerDurationLocal) ? 0 : (timerDurationLocal - elapsed);

      drawTimerPie(remainingMs, timerDurationLocal, currentFaceColorLocal);
    }

    if (timerFinishedLocal) {
      pendingServoAction = SERVO_SHAKE;

      if (activeTaskIndex >= 0 && activeTaskIndex < taskCount) {
        tasks[activeTaskIndex].pomodoros++;
        saveTasksToPrefs();

        // show harvest screen with total pomodoro count
        harvestPomodoros = tasks[activeTaskIndex].pomodoros;
        harvestEntryTime = millis();

        xSemaphoreTake(stateMutex, portMAX_DELAY);
        timerState.timerJustFinished = false;
        timerState.requestedState = HARVEST;
        xSemaphoreGive(stateMutex);

        currState = HARVEST;
        drawCurrentFace();

      } else {
        // no task selected
        pendingBuzzerAction = BUZZER_ALARM;
        xSemaphoreTake(stateMutex, portMAX_DELAY);
        timerState.timerJustFinished = false;
        xSemaphoreGive(stateMutex);
      }
    }

    vTaskDelay(pdMS_TO_TICKS(50));
  }
}

void servoTask(void *pvParameters) {
  for (;;) {
    if (pendingServoAction != SERVO_NONE) {
      ServoAction action = pendingServoAction;
      pendingServoAction = SERVO_NONE;

      switch (action) {
        case SERVO_NOD:         servoNod();        break;
        case SERVO_WIGGLE:      servoWiggle();     break;
        // case SERVO_DROOP:       servoDroop();      break;
        // case SERVO_WAKE:        servoWakeUp();     break;
        case SERVO_CENTER:      servoCenter();     break;
        case SERVO_SHAKE:       servoShake();      break;
        case SERVO_LOOK_AROUND: servoLookAround(); break;
        default: break;
      }
    }
    vTaskDelay(pdMS_TO_TICKS(20));
  }
}

void buzzerTask(void *pvParameters) {
  for (;;) {
    if (pendingBuzzerAction != BUZZER_NONE) {
      BuzzerAction action = pendingBuzzerAction;
      pendingBuzzerAction = BUZZER_NONE;

      switch (action) {
        case BUZZER_HAPPY:   playHappySong();   break;
        case BUZZER_WELCOME: playWelcomeSong(); break;
        case BUZZER_HARVEST: playHarvestSong(); break;
        case BUZZER_ALARM:   buzzAlarm();       break;
        default: break;
      }
    }
    vTaskDelay(pdMS_TO_TICKS(20));
  }
}

void setup() {
  Serial.begin(115200);
  Serial.println("Program starting...");

  // initiate neopixel
  pixels.begin();
  pixels.setBrightness(10);
  pixels.clear();
  pixels.show();

  lastSeenTime = millis();
  stateEntryTime = millis();

  // push button setups
  pinMode(forwardButtonPin, INPUT_PULLUP);
  pinMode(backwardButtonPin, INPUT_PULLUP);
  pinMode(enterButtonPin, INPUT_PULLUP);
  attachInterrupt(digitalPinToInterrupt(forwardButtonPin), onForwardButton, FALLING);
  attachInterrupt(digitalPinToInterrupt(backwardButtonPin), onBackwardButton, FALLING);
  attachInterrupt(digitalPinToInterrupt(enterButtonPin), onEnterButton, FALLING);

  // uLCD setup
  DisplaySerial.begin(9600, SERIAL_8N1, Rx, Tx);
  resetULCD();

  loadFavoriteColor();

  //servo setup
  headServo.attach(SERVO_PIN);
  headServo.write(90);
  
  delay(500);

  pinMode(buzzerPin, OUTPUT);

  // mutex setup
  stateMutex = xSemaphoreCreateMutex();

  timerState.timerActive = false;
  timerState.timerStartMs = 0;
  timerState.timerDurationMs = 0;
  timerState.timerJustFinished = false;
  timerState.requestedState = IDLE;

  // wifi setup
  WiFi.mode(WIFI_AP_STA);
  delay(500);
  WiFi.mode(WIFI_AP);
  delay(500);
  bool ok = WiFi.softAP(AP_SSID, AP_PASS);
  delay(500);
  if (!ok) {
    Serial.println("Failed to start SoftAP");
  }
  WiFi.setTxPower(WIFI_POWER_8_5dBm);

  IPAddress ip = WiFi.softAPIP();
  delay(500);
  Serial.print("AP IP address: ");
  Serial.println(ip);

  loadUserName();
  server.on("/name", HTTP_GET, handleGetName);
  server.on("/name/set", HTTP_GET, handleSetName);

  server.on("/", handleRoot);
  server.on("/set", handleSetTimer);
  server.on("/cancel", handleCancelTimer);
  server.on("/status", handleStatus);

  loadTasksFromPrefs();
  server.on("/tasks", handleGetTasks);
  server.on("/tasks/add", handleAddTask);
  server.on("/tasks/update", handleUpdateTask);
  server.on("/tasks/delete", handleDeleteTask);

  server.begin();

  Serial.println("Web server started");

  Wire.begin(SDA, SCL);
  Wire.setClock(100000);
  delay(1000);
  for (byte addr = 1; addr < 127; addr++) {
    Wire.beginTransmission(addr);
    if (Wire.endTransmission() == 0) {
        Serial.print("Found: 0x");
        Serial.println(addr, HEX);
    }
  }
  // I2C: tof Sensor setup
  if (!vl53.begin(0x29, &Wire)) {
    Serial.println("VL53L0X not found");
    while(1);
  }
  Serial.println("VL53L0X found");

  // "start" state machine with welcome state
  enterState(WELCOME);

  // attatch tasks to cores
  xTaskCreatePinnedToCore(
    wifiTask,
    "wifiTask",
    8192,
    NULL,
    1,
    &wifiTaskHandle,
    0
  );

  xTaskCreatePinnedToCore(
    buzzerTask,
    "buzzerTask",
    4096,
    NULL,
    1,
    &buzzerTaskHandle,
    0
  );

  xTaskCreatePinnedToCore(
    displayTask,
    "displayTask",
    8192,
    NULL,
    1,
    &displayTaskHandle,
    1
  );

  xTaskCreatePinnedToCore(
    servoTask,
    "servoTask",
    4096,
    NULL,
    1,
    &servoTaskHandle,
    1
  );
}

void loop() {
  updateColorSelection();
  bool personPresent = isPersonNearby();

  if (personPresent) {
    lastSeenTime = millis();
    if (currState == SLEEP || currState == IDLE) {
      Serial.println("Person detected nearby");
    }
  }

  vTaskDelay(pdMS_TO_TICKS(500));

  updateStateMachine(personPresent);
}