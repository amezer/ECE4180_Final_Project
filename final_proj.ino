//------------------------
// libraries
//------------------------
#include <Preferences.h>
#include <Adafruit_NeoPixel.h>
#include <esp_sleep.h>
#include <Wire.h>
#include "Adafruit_VL53L0X.h"
#include "Adafruit_MPR121.h"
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

//------------------------
// state controls
//------------------------
enum RoboState {
  IDLE,
  SLEEP,
  HAPPY,
  INTERACTIVE,
  WELCOME,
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

// ToF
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
void saveFavoriteColor() {
  prefs.begin("robot", false);
  prefs.putInt("favColor", selectedColorIndex);
  prefs.end();
}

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

void saveUserName() {
  prefs.begin("robot", false);
  prefs.putString("userName", robotUserName);
  prefs.end();
}

void loadUserName() {
  prefs.begin("robot", true);
  String name = prefs.getString("userName", "User");
  prefs.end();
  strncpy(robotUserName, name.c_str(), 31);
  robotUserName[31] = '\0';
}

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

const char* stateToString(RoboState state) {
  switch (state) {
    case IDLE:        return "IDLE";
    case SLEEP:       return "SLEEP";
    case HAPPY:       return "HAPPY";
    case INTERACTIVE: return "INTERACTIVE";
    case WELCOME:     return "WELCOME";
    default:          return "UNKNOWN";
  }
}

void enterState(RoboState newState) {
  Serial.print("State change: ");
  Serial.print(stateToString(currState));
  Serial.print(" -> ");
  Serial.println(stateToString(newState));

  // queue servo action — runs in parallel with display update
  switch (newState) {
    case WELCOME:     pendingServoAction = SERVO_WIGGLE; break;
    case HAPPY:       pendingServoAction = SERVO_NOD;    break;
    case SLEEP:       pendingServoAction = SERVO_DROOP;  break;
    case INTERACTIVE: pendingServoAction = SERVO_LOOK_AROUND; break;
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

uint32_t getColorByIndex(int idx) {
  if (idx < 0 || idx >= NUM_COLORS) idx = 0;
  return pixels.Color(colorRGB[idx][0], colorRGB[idx][1], colorRGB[idx][2]);
}

void fillPixels(int idx) {
  uint32_t c = getColorByIndex(idx);
  for (int i = 0; i < numPixels; i++) {
    pixels.setPixelColor(i, c);
  }
  pixels.show();
}

void setRainbowStripAnimated(uint16_t offset) {
  for (int i = 0; i < numPixels; i++) {
    uint16_t hue = offset + (i * 65536L / numPixels);
    pixels.setPixelColor(i, pixels.ColorHSV(hue, 255, 180));
  }
  pixels.show();
}

void prepareForSleep() {
  // Turn off NeoPixels
  pixels.clear();
  pixels.show();

  // If you later add servo:
  headServo.detach();

  // turn off wifi
  WiFi.mode(WIFI_OFF);
}

/*
  TODO: change timer wakeup to sensor...?
*/
void enterSleepMode() {
  prepareForSleep();
  esp_sleep_enable_timer_wakeup(500000);
  esp_light_sleep_start();
}

void servoCenter() {
  headServo.write(SERVO_STOP);
}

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
  delay(400);
  headServo.write(SERVO_STOP);
}

void servoLookAround() {
  headServo.write(SERVO_SLOW_CW);
  delay(600);
  headServo.write(SERVO_STOP);
  delay(200);
  headServo.write(SERVO_SLOW_CCW);
  delay(600);
  headServo.write(SERVO_STOP);
}

void servoShake() {
  for (int i = 0; i < 5; i++) {
    headServo.write(SERVO_FAST_CW);
    delay(100);
    headServo.write(SERVO_FAST_CCW);
    delay(100);
  }
  headServo.write(SERVO_STOP);
}

// Time of Flight sensor controlls
double readDistanceMm() {
  VL53L0X_RangingMeasurementData_t measure;
  vl53.rangingTest(&measure, false);

  if (measure.RangeStatus == 4 || measure.RangeMilliMeter == 8191) return -1;
  return measure.RangeMilliMeter;
}

bool isPersonNearby() {
  double distanceMm = readDistanceMm();
  Serial.println(distanceMm);

  if (distanceMm <= 0) return false;
  return distanceMm < PRESENCE_THRESHOLD_MM;
}

// ulcd controlls
void resetULCD() {
  pinMode(LCD_RST, OUTPUT);
  digitalWrite(LCD_RST, LOW);
  delay(100);
  digitalWrite(LCD_RST, HIGH);
  delay(3000);
}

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

void updateFaceColor() {
  currentFaceColor = faceColors[selectedColorIndex];
}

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
    // case INTERACTIVE:
    //   drawHappyFace(currentFaceColor);  // replace later with drawInteractiveFace(...)
      // break;
    default:
      break;
  }
}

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

void startTimerPie(int color) {
  int cx = SCREEN_W / 2;
  int cy = SCREEN_H / 2;
  int r  = 30;

  Display.gfx_Cls();
  Display.gfx_Circle(cx, cy, r, color);

  timerPieInitialized = true;
  lastPieAngle = -90;
}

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

void buzzAlarm() {
  // Simple beep pattern
  for (int i = 0; i < 5; i++) {
    tone(buzzerPin, 2000, 200);
    delay(300);
  }
  noTone(buzzerPin);
}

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
      <p id="status">Loading...</p>

      <h3>Timer</h3>
      <input type="number" id="seconds" min="1" placeholder="Seconds (e.g. 1500 = 25min)">
      <div style="display:flex;gap:8px;">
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
          await fetch('/set?seconds=' + sec);
        }

        async function cancelTimer() {
          await fetch('/cancel');
        }

        async function updateStatus() {
          try {
            const r = await fetch('/status');
            const d = await r.json();
            const el = document.getElementById('status');
            if (d.timerActive) {
              el.textContent = 'Timer running — ' + d.remainingSec + 's remaining';
              el.style.color = 'var(--accent)';
            } else {
              el.textContent = 'No active timer';
              el.style.color = '#666';
            }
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
  server.send(200, "text/html", makePage());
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

  xSemaphoreTake(stateMutex, portMAX_DELAY);
  timerState.timerDurationMs = (unsigned long)seconds * 1000UL;
  timerState.timerStartMs = millis();
  timerState.timerActive = true;
  timerState.timerJustFinished = false;
  timerState.requestedState = INTERACTIVE;
  xSemaphoreGive(stateMutex);

  timerPieInitialized = false;
  lastPieAngle = -90;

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
  json += ",";
  json += "\"remainingSec\":";
  json += String(remainingSec);
  json += "}";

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
/*
  TODOS:
  - add screen display per stage
  - buzzer/speaker
  - servo motor moves
  - watchdog procs when no one around
*/
void updateStateMachine(bool personPresent) {
  unsigned long now = millis();

  switch (currState) {
    case WELCOME: {
      setRainbowStripAnimated(rainbowOffset);
      rainbowOffset += 512;

      if (now - stateEntryTime > 4000) {
        enterState(IDLE);
      }
      break;
    }
    case IDLE:
      if (personPresent) {
        enterState(HAPPY);
      } else if (now - lastSeenTime > NO_PERSON_TIMEOUT_MS) {
        enterState(SLEEP);
      } else {
        // drawIdleFace(currentFaceColor);
        // fillPixels(3);  // blue
      }
      break;

    case HAPPY:
      if (!personPresent && (now - stateEntryTime > IDLE_THRESHOLD)) {
        enterState(IDLE);
      } else {
        // drawHappyFace(currentFaceColor);
        // setRainbowStripAnimated(rainbowOffset);
        // rainbowOffset += 256;
      }
      break;

    case INTERACTIVE: {
      fillPixels(5);  // purple
      bool timerStillActive = false;

      xSemaphoreTake(stateMutex, portMAX_DELAY);
      timerStillActive = timerState.timerActive;
      xSemaphoreGive(stateMutex);

      if (!timerStillActive && (now - stateEntryTime > IDLE_THRESHOLD)) {
        lastTimerDisplaySec = -1;
        timerPieInitialized = false;
        lastPieAngle = -90;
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

      switch (requestedStateLocal) {
        case WELCOME:
        case HAPPY:
        case IDLE:
        case SLEEP:
          drawCurrentFace();
          break;
        case INTERACTIVE:
          break;
      }
    }

    // rainbow runs here at 50ms intervals — smooth and consistent brightness
    if (currState == HAPPY || currState == WELCOME) {
      for (int i = 0; i < numPixels; i++) {
        uint16_t hue = localRainbowOffset + (i * 65536L / numPixels);
        // use raw color math, bypass setBrightness interference
        uint32_t color = pixels.ColorHSV(hue, 255, 100);  // value=100 keeps it dim and even
        pixels.setPixelColor(i, color);
      }
      pixels.show();
      localRainbowOffset += 512;
    }

    if (currState == IDLE) {
      fillPixels(3);  // move idle blue fill here too so it doesn't conflict
    }

    if (currState == INTERACTIVE && timerActiveLocal) {
      unsigned long elapsed = millis() - timerStartLocal;
      unsigned long remainingMs =
        (elapsed >= timerDurationLocal) ? 0 : (timerDurationLocal - elapsed);
      int remainingSec = (remainingMs + 999) / 1000;

      if (remainingSec != lastDisplayedSec) {
        drawTimerPie(remainingMs, timerDurationLocal, currentFaceColorLocal);
        lastDisplayedSec = remainingSec;
      }
    }

    if (timerFinishedLocal) {
      buzzAlarm();
      pendingServoAction = SERVO_SHAKE;
      xSemaphoreTake(stateMutex, portMAX_DELAY);
      timerState.timerJustFinished = false;
      xSemaphoreGive(stateMutex);
    }

    vTaskDelay(pdMS_TO_TICKS(50));
  }
}

void servoTask(void *pvParameters) {
  for (;;) {
    if (pendingServoAction != SERVO_NONE) {
      ServoAction action = pendingServoAction;
      pendingServoAction = SERVO_NONE;  // clear immediately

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
  // tof Sensor setup
  if (!vl53.begin(0x29, &Wire)) {
    Serial.println("VL53L0X not found");
    while(1);
  }
  Serial.println("VL53L0X found");

  enterState(WELCOME);
  drawCurrentFace();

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