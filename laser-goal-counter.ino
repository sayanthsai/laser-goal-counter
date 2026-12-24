/*
  =========================================================
   FOOTBALL GOAL DETECTOR  -  ESP32
  =========================================================
  A laser + LDR across each goal. When the ball breaks the
  beam, a goal is counted.

  MODES  (choose with one button after power on)
    1. 2-PLAYER   : normal match. Goals for both players + match time.
    2. MOST GOALS : 1 player. Score as many goals as you can in the set time.
    3. ONE GOAL   : 1 player. Score 1 goal before the time runs out.
    4. SET TIME   : set the time for modes 2 and 3 (kept after power off).

  BUTTON
    Short press        = next mode / change value
    Long press (~1 s)  = select / OK
    During a game, long press = stop the game

  OUTPUT
    128x64 OLED (SSD1306 or SH1106, I2C, U8g2 library) AND the
    Serial Monitor (115200 baud).
    Works with no OLED connected: plug one in later and restart.

  WIRING
    LDR module 1 (goal 1) : VCC -> 3V3, GND -> GND, DO -> GPIO 34
    LDR module 2 (goal 2) : VCC -> 3V3, GND -> GND, DO -> GPIO 35
        Use 3V3 for the LDR modules, NOT 5V (GPIO 34/35 can't take 5 V).
    Lasers                : + -> 5V (VIN), - -> GND
    Button                : one leg -> GPIO 4, other leg -> GND
    Buzzer (optional)     : + -> GPIO 25, - -> GND
    OLED                  : VCC -> 3V3, GND -> GND, SDA -> GPIO 21, SCL -> GPIO 22

  LIBRARIES (Arduino IDE > Tools > Manage Libraries)
    "U8g2" by oliver
*/

#include <Wire.h>
#include <U8g2lib.h>
#include <Preferences.h>

// ------------------------- PINS -------------------------
const int GOAL_PIN[2] = {34, 35};   // LDR module DO pins (goal 1, goal 2)
const int BUTTON_PIN  = 4;          // set to 0 to use the BOOT button on the board
const int BUZZER_PIN  = 25;         // set to -1 if you have no buzzer
const int OLED_SDA    = 21;
const int OLED_SCL    = 22;

// ----------------------- SETTINGS -----------------------
// LDR modules give HIGH on DO when it's dark (beam blocked).
// If goals count with nothing in the goal, change HIGH to LOW.
const int  BEAM_BLOCKED = HIGH;

// Goal on GPIO 34 = point for P1, goal on GPIO 35 = point for P2.
// If the points go to the wrong player, set this to true.
const bool SWAP_PLAYERS = false;

const unsigned long LONG_PRESS_MS = 800;   // hold time for a long press
const unsigned long GOAL_LOCK_MS  = 1500;  // after a goal, ignore that goal for 1.5 s
const unsigned long CLEAR_MS      = 300;   // beam must be clear this long before the next goal

const int TIME_CHOICES[] = {5, 10, 15, 20, 30, 45, 60, 90, 120, 180, 300};  // seconds
const int NUM_CHOICES = sizeof(TIME_CHOICES) / sizeof(TIME_CHOICES[0]);

// ------------------------- OLED -------------------------
// 0.96" OLED = SSD1306. If you have a 1.3" OLED and the picture is
// shifted or noisy, it is probably SH1106: use the second line instead.
U8G2_SSD1306_128X64_NONAME_F_HW_I2C u8g2(U8G2_R0, U8X8_PIN_NONE, OLED_SCL, OLED_SDA);
// U8G2_SH1106_128X64_NONAME_F_HW_I2C u8g2(U8G2_R0, U8X8_PIN_NONE, OLED_SCL, OLED_SDA);
bool oledOK = false;

Preferences prefs;

// ------------------- MODES AND STATES -------------------
enum Mode  { MODE_2P, MODE_MOST, MODE_ONE, MODE_SET, NUM_MODES };
const char* MODE_NAME[NUM_MODES] = {"2-PLAYER", "MOST GOALS", "ONE GOAL", "SET TIME"};

enum State { MENU, SETTING, COUNTDOWN, PLAYING, RESULT };
enum Press { NO_PRESS, SHORT_PRESS, LONG_PRESS };

State state   = MENU;
int   menuPos = 0;
int   mode    = MODE_2P;

int timeMost = 60;   // seconds for MOST GOALS
int timeOne  = 10;   // seconds for ONE GOAL
int bestMost = 0;    // best score in MOST GOALS (saved)

int  scoreP1 = 0, scoreP2 = 0, goals = 0;
bool won = false, newBest = false;
unsigned long startMs = 0, endMs = 0, countdownMs = 0;
long lastSecond = -1;
int  lastCount  = -1;

int setStep = 0;     // 0 = MOST GOALS time, 1 = ONE GOAL time
int setPos  = 0;

unsigned long beepUntil = 0;

// ---------------------- GOAL SENSING ----------------------
// The interrupt catches even a very fast ball.
volatile bool hit[2] = {false, false};
void IRAM_ATTR hitGoal1() { hit[0] = true; }
void IRAM_ATTR hitGoal2() { hit[1] = true; }

bool armed[2]                  = {true, true};
bool beamBlocked[2]            = {false, false};
bool shownBlocked[2]           = {false, false};
unsigned long lastGoalMs[2]    = {0, 0};
unsigned long lastBlockedMs[2] = {0, 0};

// ------------------------ HELPERS ------------------------
void beep(int ms) { beepUntil = millis() + ms; }

bool isBlocked(int i) { return digitalRead(GOAL_PIN[i]) == BEAM_BLOCKED; }

String mmss(unsigned long ms) {
  unsigned long s = ms / 1000;
  char buf[16];
  snprintf(buf, sizeof(buf), "%lu:%02lu", s / 60, s % 60);
  return String(buf);
}

// time left, rounded up (so it shows 0:01 until the very end)
String mmssLeft(unsigned long ms) { return mmss(ms + 999); }

int choiceIndex(int seconds) {
  for (int i = 0; i < NUM_CHOICES; i++)
    if (TIME_CHOICES[i] == seconds) return i;
  return 6;  // 60 s
}

unsigned long timeLimitMs() {
  return (unsigned long)(mode == MODE_MOST ? timeMost : timeOne) * 1000UL;
}

// ----------------------- BUTTON -----------------------
Press readButton() {
  static bool lastRaw = false, stable = false, longDone = false;
  static unsigned long changeMs = 0, downMs = 0;
  unsigned long now = millis();
  bool raw = digitalRead(BUTTON_PIN) == LOW;   // pressed = LOW

  if (raw != lastRaw) { lastRaw = raw; changeMs = now; }
  if (now - changeMs > 30 && raw != stable) {   // 30 ms debounce
    stable = raw;
    if (stable) { downMs = now; longDone = false; }
    else if (!longDone) return SHORT_PRESS;
  }
  if (stable && !longDone && now - downMs >= LONG_PRESS_MS) {
    longDone = true;
    return LONG_PRESS;
  }
  return NO_PRESS;
}

// ------------------- SERIAL MONITOR -------------------
void printMenu() {
  Serial.println();
  Serial.println("============ MENU ============");
  for (int i = 0; i < NUM_MODES; i++) {
    Serial.printf("%s %d. %s", i == menuPos ? " >" : "  ", i + 1, MODE_NAME[i]);
    if (i == MODE_MOST) Serial.printf("  (%d s)", timeMost);
    if (i == MODE_ONE)  Serial.printf("  (%d s)", timeOne);
    Serial.println();
  }
  Serial.println("Short press = next, long press = select");
}

void printSetting() {
  Serial.printf("Set time for %s: %d s   (short press = change, long press = OK)\n",
                setStep == 0 ? "MOST GOALS" : "ONE GOAL", TIME_CHOICES[setPos]);
}

void printStatus() {
  unsigned long el = millis() - startMs;
  if (mode == MODE_2P)
    Serial.printf("[2-PLAYER]  time %s   P1 %d - %d P2\n", mmss(el).c_str(), scoreP1, scoreP2);
  else if (mode == MODE_MOST)
    Serial.printf("[MOST GOALS]  time left %s   goals %d\n", mmssLeft(timeLimitMs() - el).c_str(), goals);
  else
    Serial.printf("[ONE GOAL]  time left %s\n", mmssLeft(timeLimitMs() - el).c_str());
}

// ------------------------ OLED (U8g2) ------------------------
#define FONT_SMALL u8g2_font_6x10_tf        // 21 characters per line
#define FONT_MED   u8g2_font_helvB12_tr     // bold headings
#define FONT_BIG   u8g2_font_logisoso24_tr  // scores and times
#define FONT_HUGE  u8g2_font_logisoso32_tn  // countdown numbers

// y is the text baseline (bottom of the letters), as U8g2 uses
void leftStr(int x, int y, const String& s) {
  u8g2.setFont(FONT_SMALL);
  u8g2.drawStr(x, y, s.c_str());
}

void rightStr(int y, const String& s) {
  u8g2.setFont(FONT_SMALL);
  u8g2.drawStr(128 - u8g2.getStrWidth(s.c_str()), y, s.c_str());
}

void centerStr(const uint8_t* font, int y, const String& s) {
  u8g2.setFont(font);
  int w = u8g2.getStrWidth(s.c_str());
  u8g2.drawStr(w < 128 ? (128 - w) / 2 : 0, y, s.c_str());
}

void drawScreen() {
  if (!oledOK) return;
  unsigned long now = millis();
  u8g2.clearBuffer();
  u8g2.setFontMode(1);
  u8g2.setDrawColor(1);

  if (state == MENU) {
    leftStr(0, 8, "Press:next  Hold:OK");
    for (int i = 0; i < NUM_MODES; i++) {
      int y = 19 + i * 10;
      String item = String(i + 1) + ". " + MODE_NAME[i];
      if (i == MODE_MOST) item += " " + String(timeMost) + "s";
      if (i == MODE_ONE)  item += " " + String(timeOne) + "s";
      if (i == menuPos) {                 // highlight the selected mode
        u8g2.drawBox(0, y - 8, 128, 11);
        u8g2.setDrawColor(0);
      }
      leftStr(3, y, item);
      u8g2.setDrawColor(1);
    }
    leftStr(0, 61, String("G1:") + (beamBlocked[0] ? "BLOCKED" : "OK"));
    leftStr(66, 61, String("G2:") + (beamBlocked[1] ? "BLOCKED" : "OK"));
  }

  else if (state == SETTING) {
    centerStr(FONT_SMALL, 8, "SET TIME");
    centerStr(FONT_SMALL, 20, setStep == 0 ? "for MOST GOALS" : "for ONE GOAL");
    centerStr(FONT_BIG, 49, String(TIME_CHOICES[setPos]) + " s");
    centerStr(FONT_SMALL, 61, "Press:change Hold:OK");
  }

  else if (state == COUNTDOWN) {
    int n = 3 - (int)((now - countdownMs) / 1000);
    if (n < 1) n = 1;
    centerStr(FONT_SMALL, 8, MODE_NAME[mode]);
    centerStr(FONT_HUGE, 48, String(n));
    centerStr(FONT_SMALL, 61, "Get ready!");
  }

  else if (state == PLAYING) {
    unsigned long el = now - startMs;
    leftStr(0, 8, MODE_NAME[mode]);

    if (mode == MODE_2P) {
      rightStr(8, mmss(el));
      leftStr(16, 21, "P1");
      leftStr(100, 21, "P2");
      u8g2.setFont(FONT_BIG);
      String a = String(scoreP1), b = String(scoreP2);
      u8g2.drawStr(22 - u8g2.getStrWidth(a.c_str()) / 2, 49, a.c_str());
      u8g2.drawStr(64 - u8g2.getStrWidth("-") / 2, 49, "-");
      u8g2.drawStr(106 - u8g2.getStrWidth(b.c_str()) / 2, 49, b.c_str());
      centerStr(FONT_SMALL, 61, "Hold: end game");
    }
    else if (mode == MODE_MOST) {
      rightStr(8, mmssLeft(timeLimitMs() - el));
      centerStr(FONT_SMALL, 21, "GOALS");
      centerStr(FONT_BIG, 49, String(goals));
      centerStr(FONT_SMALL, 61, "Best: " + String(bestMost));
    }
    else {  // ONE GOAL
      centerStr(FONT_SMALL, 21, "TIME LEFT");
      centerStr(FONT_BIG, 49, mmssLeft(timeLimitMs() - el));
      centerStr(FONT_SMALL, 61, "Score 1 goal!");
    }
  }

  else if (state == RESULT) {
    if (mode == MODE_2P) {
      centerStr(FONT_SMALL, 8, "GAME OVER");
      centerStr(FONT_BIG, 38, String(scoreP1) + "-" + String(scoreP2));
      String w = scoreP1 > scoreP2 ? "P1 WINS!" : scoreP2 > scoreP1 ? "P2 WINS!" : "DRAW";
      centerStr(FONT_SMALL, 50, w + "  " + mmss(endMs - startMs));
    }
    else if (mode == MODE_MOST) {
      centerStr(FONT_MED, 13, "TIME UP!");
      centerStr(FONT_BIG, 41, String(goals));
      String label = goals == 1 ? "goal" : "goals";
      if (newBest) label += " - NEW BEST!";
      else         label += "  (best " + String(bestMost) + ")";
      centerStr(FONT_SMALL, 51, label);
    }
    else {
      if (won) {
        centerStr(FONT_MED, 13, "YOU WIN!");
        centerStr(FONT_BIG, 43, String((endMs - startMs) / 1000.0, 1) + " s");
      } else {
        centerStr(FONT_MED, 13, "TIME UP!");
        centerStr(FONT_MED, 38, "No goal");
      }
    }
    centerStr(FONT_SMALL, 61, "Press for menu");
  }

  u8g2.sendBuffer();
}

// ------------------------ GAME ------------------------
void goMenu() {
  state = MENU;
  printMenu();
}

void startGame() {
  scoreP1 = scoreP2 = goals = 0;
  won = newBest = false;
  for (int i = 0; i < 2; i++) {
    hit[i] = false;
    armed[i] = !isBlocked(i);
  }
  startMs = millis();
  lastSecond = -1;
  state = PLAYING;
  beep(400);
  Serial.println("GO!");
}

void finishGame(bool w) {
  won = w;
  endMs = millis();
  state = RESULT;
  beep(700);
  Serial.println("------------------------------");
  if (mode == MODE_2P) {
    const char* who = scoreP1 > scoreP2 ? "P1 WINS!" : scoreP2 > scoreP1 ? "P2 WINS!" : "DRAW";
    Serial.printf("GAME OVER   P1 %d - %d P2   %s   time %s\n",
                  scoreP1, scoreP2, who, mmss(endMs - startMs).c_str());
  } else if (mode == MODE_MOST) {
    newBest = goals > bestMost;
    if (newBest) { bestMost = goals; prefs.putInt("best", bestMost); }
    Serial.printf("TIME UP!   Goals: %d   Best: %d%s\n", goals, bestMost, newBest ? "   NEW BEST!" : "");
  } else {
    if (won) Serial.printf("YOU WIN!   Goal in %.1f s\n", (endMs - startMs) / 1000.0);
    else     Serial.println("TIME UP!   No goal. Try again!");
  }
  Serial.println("------------------------------");
  Serial.println("Press the button for the menu");
}

void onGoal(int i) {
  beep(200);
  if (mode == MODE_2P) {
    bool forP1 = (i == 0) != SWAP_PLAYERS;
    if (forP1) scoreP1++; else scoreP2++;
    Serial.printf("GOAL for %s!   P1 %d - %d P2\n", forP1 ? "P1" : "P2", scoreP1, scoreP2);
  } else if (mode == MODE_MOST) {
    goals++;
    Serial.printf("GOAL!   Goals: %d\n", goals);
  } else if (mode == MODE_ONE) {
    goals = 1;
    Serial.println("GOAL!");
    finishGame(true);
  }
}

void checkGoals() {
  unsigned long now = millis();
  for (int i = 0; i < 2; i++) {
    bool blocked = isBlocked(i);
    beamBlocked[i] = blocked;
    bool gotHit = hit[i];
    hit[i] = false;
    if (blocked || gotHit) lastBlockedMs[i] = now;

    // ready for the next goal once the beam is clear again
    if (!armed[i] && !blocked && now - lastBlockedMs[i] >= CLEAR_MS && now - lastGoalMs[i] >= GOAL_LOCK_MS)
      armed[i] = true;

    if (gotHit && armed[i]) {
      armed[i] = false;
      lastGoalMs[i] = now;
      if (state == PLAYING) onGoal(i);
    }
  }
}

void selectMode(int m) {
  mode = m;
  if (m == MODE_SET) {
    state = SETTING;
    setStep = 0;
    setPos = choiceIndex(timeMost);
    Serial.println();
    Serial.println("======== SET TIME ========");
    printSetting();
  } else {
    state = COUNTDOWN;
    countdownMs = millis();
    lastCount = -1;
    Serial.println();
    Serial.printf("======== %s ========\n", MODE_NAME[m]);
    if (m == MODE_MOST) Serial.printf("Score as many goals as you can in %d s\n", timeMost);
    if (m == MODE_ONE)  Serial.printf("Score 1 goal in %d s\n", timeOne);
    if (m == MODE_2P)   Serial.println("Normal match. Long press to end the game.");
  }
}

// ------------------------ SETUP ------------------------
void setup() {
  Serial.begin(115200);
  delay(300);

  pinMode(GOAL_PIN[0], INPUT);
  pinMode(GOAL_PIN[1], INPUT);
  pinMode(BUTTON_PIN, INPUT_PULLUP);
  if (BUZZER_PIN >= 0) pinMode(BUZZER_PIN, OUTPUT);

  int edge = (BEAM_BLOCKED == HIGH) ? RISING : FALLING;
  attachInterrupt(digitalPinToInterrupt(GOAL_PIN[0]), hitGoal1, edge);
  attachInterrupt(digitalPinToInterrupt(GOAL_PIN[1]), hitGoal2, edge);

  prefs.begin("goals", false);
  timeMost = prefs.getInt("tMost", 60);
  timeOne  = prefs.getInt("tOne", 10);
  bestMost = prefs.getInt("best", 0);

  // look for the OLED at its two usual addresses
  Wire.begin(OLED_SDA, OLED_SCL);
  const uint8_t OLED_ADDR[2] = {0x3C, 0x3D};
  for (int i = 0; i < 2 && !oledOK; i++) {
    Wire.beginTransmission(OLED_ADDR[i]);
    if (Wire.endTransmission() == 0) {
      u8g2.setI2CAddress(OLED_ADDR[i] * 2);   // U8g2 wants the address x2
      u8g2.setBusClock(400000);
      oledOK = u8g2.begin();
    }
  }

  Serial.println();
  Serial.println("##############################");
  Serial.println("#   FOOTBALL GOAL DETECTOR   #");
  Serial.println("##############################");
  Serial.println(oledOK ? "OLED found." : "No OLED found - using Serial Monitor only.");

  for (int i = 0; i < 2; i++) {
    beamBlocked[i] = shownBlocked[i] = isBlocked(i);
    if (beamBlocked[i])
      Serial.printf("WARNING: goal %d beam (GPIO %d) is BLOCKED - check the laser lines up.\n", i + 1, GOAL_PIN[i]);
  }
  goMenu();
}

// ------------------------ LOOP ------------------------
unsigned long lastDraw = 0;

void loop() {
  unsigned long now = millis();
  Press p = readButton();
  checkGoals();

  switch (state) {
    case MENU:
      if (p == SHORT_PRESS) { menuPos = (menuPos + 1) % NUM_MODES; printMenu(); }
      if (p == LONG_PRESS)  selectMode(menuPos);
      // show beam changes (handy for lining up the lasers)
      for (int i = 0; i < 2; i++) {
        if (beamBlocked[i] != shownBlocked[i]) {
          shownBlocked[i] = beamBlocked[i];
          Serial.printf("Goal %d beam: %s\n", i + 1, beamBlocked[i] ? "BLOCKED" : "OK");
        }
      }
      break;

    case SETTING:
      if (p == SHORT_PRESS) { setPos = (setPos + 1) % NUM_CHOICES; printSetting(); }
      if (p == LONG_PRESS) {
        if (setStep == 0) {
          timeMost = TIME_CHOICES[setPos];
          setStep = 1;
          setPos = choiceIndex(timeOne);
          printSetting();
        } else {
          timeOne = TIME_CHOICES[setPos];
          prefs.putInt("tMost", timeMost);
          prefs.putInt("tOne", timeOne);
          Serial.printf("Saved: MOST GOALS = %d s, ONE GOAL = %d s\n", timeMost, timeOne);
          goMenu();
        }
      }
      break;

    case COUNTDOWN: {
      if (p == LONG_PRESS) { Serial.println("Cancelled."); goMenu(); break; }
      int n = 3 - (int)((now - countdownMs) / 1000);
      if (n >= 1 && n != lastCount) {
        lastCount = n;
        Serial.printf("%d...\n", n);
        beep(100);
      }
      if (now - countdownMs >= 3000) startGame();
      break;
    }

    case PLAYING: {
      if (p == LONG_PRESS) { Serial.println("Game stopped."); finishGame(false); break; }
      unsigned long el = now - startMs;
      if (mode != MODE_2P && el >= timeLimitMs()) { finishGame(false); break; }
      if ((long)(el / 1000) != lastSecond) {   // status once a second
        lastSecond = el / 1000;
        printStatus();
      }
      break;
    }

    case RESULT:
      if (p != NO_PRESS) goMenu();
      break;
  }

  if (BUZZER_PIN >= 0) digitalWrite(BUZZER_PIN, millis() < beepUntil ? HIGH : LOW);

  if (now - lastDraw >= 100) {   // refresh the OLED 10 times a second
    lastDraw = now;
    drawScreen();
  }
}