#include "safety.h"

namespace {
// Wrap-safe "a happened more than `ms` ago".
// A timestamp a few ms in the FUTURE (another task stamped it after this tick read the clock) is "not older": the signed difference
// is negative. Unsigned subtraction would wrap to ~49 days and look like a timeout.
inline bool olderThan(uint32_t now, uint32_t then, uint32_t ms) { return (int32_t)(now - then) > (int32_t)ms; }
}  // namespace

SafetyOutput safetyEvaluate(const SafetyInput& in, const SafetyParams& p, SafetyMemory* mem) {
  SafetyOutput out;

  // --- Debounced conditions are tracked in every mode so they are warm when arming. ---
  const bool tiltNow = in.imuOk && in.tiltDeg > p.tiltLimitDeg;
  if (tiltNow) {
    if (!mem->tilted) {
      mem->tilted = true;
      mem->tiltSinceMs = in.nowMs;
    }
  } else {
    mem->tilted = false;
  }

  const bool battNow = in.battKnown && in.battV < p.battCritV;
  if (battNow) {
    if (!mem->battLow) {
      mem->battLow = true;
      mem->battLowSinceMs = in.nowMs;
    }
  } else {
    mem->battLow = false;
  }

  const bool gpsGoodNow = in.gpsFix && in.gpsAgeMs <= 1500 && in.hdop <= p.hdopMax;
  if (!gpsGoodNow) {
    if (!mem->gpsBad) {
      mem->gpsBad = true;
      mem->gpsBadSinceMs = in.nowMs;
    }
  } else {
    mem->gpsBad = false;
  }

  if (in.mode == Mode::DISARMED) {
    out.reason = "";
    return out;  // allowMotion=false, disarm=false
  }

  // --- Rules that apply to every armed mode (these latch by disarming). ---
  if (mem->tilted && olderThan(in.nowMs, mem->tiltSinceMs, p.tiltDebounceMs)) {
    out.disarm = true;
    out.reason = "TILT";
    return out;
  }
  if (mem->battLow && olderThan(in.nowMs, mem->battLowSinceMs, p.battDebounceMs)) {
    out.disarm = true;
    out.reason = "BATT_CRIT";
    return out;
  }

  if (in.mode == Mode::MANUAL) {
    if (olderThan(in.nowMs, in.lastCmdMs, p.cmdTimeoutMs)) {
      out.allowMotion = false;  // stop, but stay armed so driving resumes with the next command
      out.reason = "CMD_TIMEOUT";
      return out;
    }
    out.allowMotion = true;
    return out;
  }

  // --- AUTO ---
  if (olderThan(in.nowMs, in.lastHbMs, p.linkTimeoutMs)) {
    out.disarm = true;
    out.reason = "LINK_LOST";
    return out;
  }
  if (in.follow == FollowState::FINISHED) {
    out.disarm = true;
    out.reason = "PATH_DONE";
    return out;
  }
  if (in.follow != FollowState::RUNNING) {
    out.disarm = true;
    out.reason = in.follow == FollowState::IDLE ? "NO_PATH" : followStateName(in.follow);
    return out;
  }
  if (!in.imuOk || !in.yawValid) {
    out.disarm = true;
    out.reason = "NO_HEADING";
    return out;
  }
  if (mem->gpsBad) {
    if (olderThan(in.nowMs, mem->gpsBadSinceMs, p.gpsGraceMs)) {
      out.disarm = true;
      out.reason = "NO_FIX";
      return out;
    }
    out.allowMotion = false;  // inside the grace window: hold still, do not give up yet
    out.reason = "GPS_HOLD";
    return out;
  }
  out.allowMotion = true;
  return out;
}

bool safetyCanArm(const SafetyInput& in, const SafetyParams& p, const char** why) {
  const char* dummy;
  if (!why) why = &dummy;
  if (in.imuOk && in.tiltDeg > 25.0f) {
    *why = "rover is tilted";
    return false;
  }
  if (in.battKnown && in.battV < p.battCritV + 0.3f) {
    *why = "battery too low";
    return false;
  }
  *why = "";
  return true;
}

bool safetyCanStartAuto(const SafetyInput& in, const SafetyParams& p, const char** why) {
  const char* dummy;
  if (!why) why = &dummy;
  if (!safetyCanArm(in, p, why)) return false;
  if (!(in.gpsFix && in.gpsAgeMs <= 1500)) {
    *why = "no GPS fix";
    return false;
  }
  if (in.hdop > p.hdopMax) {
    *why = "GPS accuracy too low (HDOP)";
    return false;
  }
  if (!in.imuOk) {
    *why = "IMU not responding";
    return false;
  }
  if (!in.yawValid) {
    *why = "heading not aligned: drive forward ~5 m in manual first";
    return false;
  }
  *why = "";
  return true;
}

SafetyParams stateSafetyParams(const RuntimeConfig& c) {
  SafetyParams p;
  p.cmdTimeoutMs = c.cmdTimeoutMs;
  p.linkTimeoutMs = c.linkTimeoutMs;
  p.hdopMax = c.hdopMax;
  p.tiltLimitDeg = IMU_TILT_LIMIT_DEG;
  p.battCritV = c.battCritV;
  return p;
}

SafetyInput stateSafetyInput(const RoverState& s, uint32_t nowMs) {
  SafetyInput in;
  in.mode = s.mode;
  in.nowMs = nowMs;
  in.lastCmdMs = s.lastCmdMs;
  in.lastHbMs = s.lastHbMs;
  in.gpsFix = s.gps.fix;
  in.gpsAgeMs = s.gps.fixAgeMs;
  in.hdop = s.gps.hdop;
  in.imuOk = s.imu.ok;
  in.yawValid = s.imu.yawValid;
  in.tiltDeg = s.imu.tiltDeg;
  in.battKnown = s.battKnown;
  in.battV = s.battV;
  in.follow = s.follow.state;
  return in;
}

#ifdef ARDUINO
#include <esp_task_wdt.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>
#include <string.h>
#include <sys/time.h>
#include <Preferences.h>
#include <esp_system.h>
#include "autotest.h"
#include "github_log.h"
#include "motors.h"

namespace {
struct TraceSample { int16_t rate; int16_t c; int8_t l; int8_t r; uint8_t flags; uint8_t dt; };
constexpr int TRACE_N = 1000;
TraceSample g_trace[TRACE_N];
volatile uint32_t g_traceHead = 0;  // total samples written
int8_t pct(float v) { return (int8_t)lroundf(constrain(v, -1.0f, 1.0f) * 100.0f); }
}  // namespace

String traceDump() {
  const uint32_t head = g_traceHead;
  const uint32_t n = head < TRACE_N ? head : TRACE_N;
  String s;
  s.reserve(n * 22 + 32);
  s += "n=";
  s += n;
  s += "\n";
  char line[48];
  for (uint32_t i = 0; i < n; i++) {
    const TraceSample& t = g_trace[(head - n + i) % TRACE_N];
    snprintf(line, sizeof(line), "%d,%d,%d,%d,%u,%u\n", t.rate, t.c, t.l, t.r, (unsigned)t.flags, (unsigned)t.dt);
    s += line;
  }
  return s;
}

RoverState g_state;
static SemaphoreHandle_t g_mux = nullptr;

void stateBegin() {
  if (!g_mux) g_mux = xSemaphoreCreateMutex();
  g_state.cfg = RuntimeConfig();
  g_state.modeSinceMs = millis();
}

StateLock::StateLock() {
  if (g_mux) xSemaphoreTake(g_mux, portMAX_DELAY);
}
StateLock::~StateLock() {
  if (g_mux) xSemaphoreGive(g_mux);
}

RoverState stateSnapshot() {
  StateLock l;
  return g_state;
}



static void setMode(Mode m, const char* reason) {
  g_state.mode = m;
  g_state.modeSinceMs = millis();
  strncpy(g_state.stopReason, reason ? reason : "", sizeof(g_state.stopReason) - 1);
  g_state.stopReason[sizeof(g_state.stopReason) - 1] = '\0';
  g_state.cmdThrottle = g_state.cmdTurn = 0;
  g_state.benchWheel = -1;
}

bool stateArm(const char** why) {
  StateLock l;
  const char* dummy;
  if (!why) why = &dummy;
  if (g_state.mode != Mode::DISARMED) {
    *why = "already armed";
    return false;
  }
  const SafetyInput in = stateSafetyInput(g_state, millis());
  if (!safetyCanArm(in, stateSafetyParams(g_state.cfg), why)) return false;
  setMode(Mode::MANUAL, "");
  g_state.lastCmdMs = 0;  // no motion until the first fresh command arrives
  g_state.lastHbMs = millis();
  *why = "";
  return true;
}

void stateDisarm(const char* reason) {
  StateLock l;
  if (g_state.mode == Mode::DISARMED) {
    if (reason && *reason) strncpy(g_state.stopReason, reason, sizeof(g_state.stopReason) - 1);
    return;
  }
  setMode(Mode::DISARMED, reason);
}

bool stateStartAuto(const char** why) {
  StateLock l;
  const char* dummy;
  if (!why) why = &dummy;
  const SafetyInput in = stateSafetyInput(g_state, millis());
  if (!safetyCanStartAuto(in, stateSafetyParams(g_state.cfg), why)) return false;
  setMode(Mode::AUTO, "");
  g_state.lastHbMs = millis();
  *why = "";
  return true;
}

void stateDrive(float throttle, float turn) {
  StateLock l;
  if (!isfinite(throttle) || !isfinite(turn)) {  // garbage from the network means "stop"
    throttle = turn = 0;
  }
  g_state.cmdThrottle = constrain(throttle, -1.0f, 1.0f);
  g_state.cmdTurn = constrain(turn, -1.0f, 1.0f);
  g_state.lastCmdMs = millis();
  g_state.lastHbMs = g_state.lastCmdMs;
}

void stateHeartbeat() {
  StateLock l;
  g_state.lastHbMs = millis();
}

namespace {
// ---- stand-alone test: the state machine lives in the control task; the page only reads this copy and sends requests ----
AutoTest g_at;
portMUX_TYPE g_atMux = portMUX_INITIALIZER_UNLOCKED;
struct AtPub {
  uint8_t state = 0;
  bool busy = false;
  const char* reason = "";
  uint16_t cycle = 0;
  float legS = 0, elapsed = 0, countdown = 0;
} g_atPub;
volatile bool g_atReqStart = false;
volatile bool g_atReqAbort = false;
const char* volatile g_atAbortWhy = "stopped by request";

const char* const kAtNames[] = {"OFF", "WAITING", "COUNTDOWN", "FORWARD", "PAUSE", "BACK", "PAUSE", "DONE", "ABORTED"};

void atPublish() {
  AtPub p;
  p.state = (uint8_t)g_at.state();
  p.busy = g_at.busy();
  p.reason = g_at.reason();
  p.cycle = g_at.cycle();
  p.legS = g_at.legSeconds();
  p.elapsed = g_at.elapsedS();
  p.countdown = g_at.countdownLeftS();
  portENTER_CRITICAL(&g_atMux);
  g_atPub = p;
  portEXIT_CRITICAL(&g_atMux);
}
AtPub atRead() {
  portENTER_CRITICAL(&g_atMux);
  const AtPub p = g_atPub;
  portEXIT_CRITICAL(&g_atMux);
  return p;
}
}  // namespace

namespace {

SafetyMemory g_safeMem;
#if BATT_SENSE_ENABLED
float g_battFilt = 0;
bool g_battSeen = false;
uint32_t g_battMs = 0;
#endif

void readBattery(uint32_t now, bool* known, float* volts) {
#if BATT_SENSE_ENABLED
  if (now - g_battMs >= 100) {
    g_battMs = now;
    uint32_t mv = 0;
    for (int i = 0; i < 8; i++) mv += analogReadMilliVolts(PIN_BATT_ADC);
    const float v = (mv / 8.0f) / 1000.0f * BATT_DIVIDER_RATIO * BATT_CAL_FACTOR;
    g_battFilt = g_battSeen ? g_battFilt + 0.1f * (v - g_battFilt) : v;
    g_battSeen = true;
  }
  *known = g_battSeen;
  *volts = g_battFilt;
#else
  (void)now;
  *known = false;  // no divider fitted: unknown, and no battery failsafe (see config.h)
  *volts = 0;
#endif
}

void controlTask(void*) {
  esp_task_wdt_add(nullptr);
  TickType_t wake = xTaskGetTickCount();
  uint32_t prevUs = micros();
  FollowCmd fc;  // last follower command
  FollowStatus fs;
  ImuWindow imuWin;            // raw IMU readings averaged between two log rows
  StraightMonitor straight;    // veer from a straight line while no turn is commanded
  HeadingHold hold;            // gyro correction that keeps straight manual driving straight
  HoldMode holdModePrev = HOLD_OFF;
  bool straightWas = false;    // the last manual command was straight: the PID keeps steering while the rover slows to a stop
  int straightDir = 1;
  StallGuard stall;            // cuts the motors when a commanded turn does not rotate the rover
  bool stallLogged = false;
  bool logWasOn = false;
  uint32_t fixesSinceRow = 0, lastRowMs = 0, lastGgaMs = 0;
  AtState atPrev = AtState::OFF;
  float atWorstErr = 0;        // largest heading error during the leg in progress
  uint8_t atWorstMode = 0;     // worst hold mode during the leg (2 = ran without the gyro)

  for (;;) {
    vTaskDelayUntil(&wake, pdMS_TO_TICKS(CONTROL_PERIOD_MS));
    const uint32_t nowUs = micros();
    float dt = (nowUs - prevUs) * 1e-6f;
    prevUs = nowUs;
    if (!(dt > 0.001f)) dt = 0.001f;
    if (dt > 0.1f) dt = 0.1f;
    const uint32_t now = millis();

    // ---- 1. Sensors ----
    const uint8_t ev = gpsUpdate();
    imuUpdate(dt);
    GpsData gp = gpsGet();
    if ((ev & NMEA_RMC) && gp.courseValid) imuFeedGpsCourse(gp.courseDeg, gp.speedMps);
    const ImuData im = imuGet();
    bool battKnown;
    float battV;
    readBattery(now, &battKnown, &battV);
    const bool newFix = (ev & NMEA_GGA) != 0;
    if (newFix) lastGgaMs = now;
    imuWin.add(im);

    // ---- 2. Publish sensors, take a consistent snapshot of commands and mode ----
    RoverState s;
    {
      StateLock l;
      g_state.gps = gp;
      g_state.imu = im;
      g_state.battKnown = battKnown;
      g_state.battV = battV;
      s = g_state;
    }

    // ---- 2b. Stand-alone forward/back test: does nothing unless it was armed at power-on (or started by hand on the bench) ----
    if (g_atReqAbort) {
      g_atReqAbort = false;
      g_at.abort(g_atAbortWhy);
    }
    if (g_atReqStart) {
      g_atReqStart = false;
      if (!g_at.busy() && s.mode == Mode::DISARMED) g_at.enable();
    }
    if (g_at.enabled()) {
      AtIn ai;
      ai.ready = im.ok && im.calibrated && !im.calibrating && im.tiltDeg < 10.0f;
      ai.imuOk = im.ok;
      ai.armed = s.mode == Mode::MANUAL;
      ai.headingErrDeg = hold.errorDeg();
      {
        float ap[W_COUNT];
        motorsGetApplied(ap);
        ai.wheelsOn = false;
        for (int k = 0; k < W_COUNT; k++) if (fabsf(ap[k]) > 0.05f) ai.wheelsOn = true;
      }
      const AtOut ao = g_at.step(dt, ai);
      if (ao.wantArm) {
        const char* why = "";
        if (!stateArm(&why)) g_at.armRefused(why);
      }
      if (ao.drive) stateDrive(ao.throttle, 0.0f);  // every tick: the command never goes stale, and 0 = hold still between legs
      if (ao.disarm && s.mode != Mode::DISARMED) stateDisarm(g_at.state() == AtState::DONE ? "AUTOTEST_END" : "AUTOTEST_ABORT");
      if (ao.wantArm || ao.drive || ao.disarm) s = stateSnapshot();

      if (g_at.running()) {
        atWorstErr = fmaxf(atWorstErr, fabsf(hold.errorDeg()));
        atWorstMode = (uint8_t)fmaxf((float)atWorstMode, (float)hold.mode());
      }
      int dir = 0;
      float secs = 0;
      uint16_t idx = 0;
      char ev[64];  // the log row keeps the first 23 characters
      if (g_at.legJustStarted(&dir)) {
        atWorstErr = 0;
        atWorstMode = 0;
        if (g_at.state() == AtState::FWD && g_at.cycle() == 1) logEvent(s, "AT:GO");
      }
      if (g_at.takeLegEnd(&dir, &secs, &idx)) {  // one row per leg: how long, where the heading ended, worst error, gyro used?
        snprintf(ev, sizeof(ev), "AT:%c%u %.1fs e%+.1f x%.1f%s", dir > 0 ? 'F' : 'B', (unsigned)idx, (double)secs, (double)hold.errorDeg(),
                 (double)atWorstErr, atWorstMode >= HOLD_TRIM ? "!" : "");
        logEvent(s, ev);
      }
      if (g_at.state() != atPrev) {
        if (g_at.state() == AtState::ABORTED || g_at.state() == AtState::DONE) {
          snprintf(ev, sizeof(ev), "AT:%s", g_at.reason());
          logEvent(s, ev);
          serialLog(g_at.state() == AtState::DONE ? "INFO" : "WARN", "auto test %s: %s", g_at.state() == AtState::DONE ? "finished" : "ABORTED", g_at.reason());
        } else if (g_at.state() == AtState::COUNTDOWN) {
          serialLog("INFO", "auto test: countdown, the rover drives in %d s", (int)AUTOTEST_COUNTDOWN_S);
        }
        atPrev = g_at.state();
      }
      atPublish();
    }

    // ---- 3. Path following (AUTO only) ----
    if (s.mode == Mode::AUTO) {
      FollowCmd c;
      FollowStatus st;
      if (pathAutoStep(gp, newFix, im, dt, &c, &st)) {
        fc = c;
        fs = st;
      } else if (fs.state == FollowState::IDLE) {
        // The path lock was busy on the very first AUTO tick: that is "unknown", not "no path".
        fs.state = FollowState::RUNNING;
      }  // otherwise reuse the last command for this 10 ms tick
    } else {
      fc = FollowCmd();
      fs = FollowStatus();
    }
    if (newFix && s.recording) pathRecFeed(gp, im, s.cfg);

    // ---- 4. Safety: ONE function decides whether anything may move ----
    SafetyInput in = stateSafetyInput(s, now);
    in.follow = s.mode == Mode::AUTO ? fs.state : FollowState::IDLE;
    const SafetyOutput so = safetyEvaluate(in, stateSafetyParams(s.cfg), &g_safeMem);

    // ---- 5. Act ----
    const bool manualOk = !so.disarm && so.allowMotion && s.mode == Mode::MANUAL;
    const bool straightCmd = manualOk && manualIsStraight(s.cmdThrottle, s.cmdTurn);
    if (straightCmd) {
      straightWas = true;
      straightDir = s.cmdThrottle >= 0.0f ? 1 : -1;
    }
    // After a release (command back to 0) the wheels still ramp down for a moment: keep the PID on until they have stopped,
    // so the stop does not swing the heading. A turn command or anything that stops the motors ends it at once.
    const bool slowing = manualOk && straightWas && !straightCmd && !manualIsTurn(s.cmdThrottle, s.cmdTurn) && !motorsStopped();
    if (!straightCmd && !slowing) straightWas = false;
    // A deliberate turn, a stall, a disarm or leaving manual mode changes the heading on purpose: the anchor starts over.
    if (!manualOk || manualIsTurn(s.cmdThrottle, s.cmdTurn)) hold.breakAnchor();
    hold.setParams(holdGetParams());
    const float holdC = hold.update(dt, im.yawRateDps, im.ok, straightCmd || slowing, straightCmd ? straightDir : (slowing ? straightDir : 1));
    if (hold.mode() != holdModePrev) {
      if (hold.mode() == HOLD_TRIM) serialLog("WARN", "heading hold: gyro lost, driving on the learned trim only (open loop)");
      else if (holdModePrev == HOLD_TRIM && hold.mode() == HOLD_GYRO) serialLog("INFO", "heading hold: gyro back, closed loop again");
      holdModePrev = hold.mode();
    }
    const bool turnActive = !so.disarm && so.allowMotion && s.mode == Mode::MANUAL && manualIsTurn(s.cmdThrottle, s.cmdTurn);
    const bool stalled = stall.update(dt, im.yawRateDps, im.ok, turnActive);
    if (stalled) hold.breakAnchor();
    if (stalled && !stallLogged) serialLog("WARN", "turn stalled (no rotation for %.1f s): motors cut until the button is released", (double)StallGuard::LIMIT_S);
    stallLogged = stalled;
    if (so.disarm) {
      motorsStop();
      pathAutoStop();
      stateDisarm(so.reason);
    } else if (!so.allowMotion) {
      // Bench (wiring check): one wheel, briefly, only while DISARMED and only if it was just requested.
      const bool bench = s.mode == Mode::DISARMED && s.benchWheel >= 0 && s.benchWheel < W_COUNT && now < s.benchUntilMs;
      if (bench) {
        float t[W_COUNT] = {0, 0, 0, 0};
        t[s.benchWheel] = constrain(s.benchValue, -0.5f, 0.5f);
        motorsSetWheels(t);
      } else {
        motorsStop();
      }
    } else if (s.mode == Mode::MANUAL) {
      if (stalled) motorsDrive(0.0f, 0.0f, 1.0f);
      else motorsDrive(s.cmdThrottle, s.cmdTurn, s.cfg.maxSpeed, MANUAL_POWER, holdC);
    } else if (s.mode == Mode::AUTO) {
      motorsDrive(fc.throttle, fc.turn, 1.0f);
    }
    motorsUpdate(dt);
    if (s.mode == Mode::MANUAL && (straightCmd || slowing || !motorsStopped() || fabsf(s.cmdThrottle) > 0.0f)) {
      float ap[W_COUNT];
      motorsGetApplied(ap);
      const WheelSpeeds o = applyHold(WheelSpeeds{ap[W_FL], ap[W_FR], ap[W_RL], ap[W_RR]}, holdC);
      TraceSample& t = g_trace[g_traceHead % TRACE_N];
      t.rate = (int16_t)constrain(lroundf((isfinite(im.yawRateDps) ? im.yawRateDps : 0.0f) * 20.0f), -32000L, 32000L);
      t.c = (int16_t)lroundf(holdC * 1000.0f);
      t.l = pct(o.fl);
      t.r = pct(o.fr);
      t.flags = (uint8_t)((straightCmd || slowing ? 1 : 0) | (im.ok ? 2 : 0) | ((uint8_t)hold.mode() << 2) | (fabsf(s.cmdThrottle) > 0.0f ? 16 : 0));
      t.dt = (uint8_t)constrain(lroundf(dt * 1000.0f), 0L, 255L);
      g_traceHead = g_traceHead + 1;
    }

    // ---- 6. Straight-line check and the log sample ----
    // The commands that were actually applied: a turn the operator or the follower asked for is not "drift".
    float appliedT = 0, appliedS = 0;
    if (!so.disarm && so.allowMotion) {
      if (s.mode == Mode::MANUAL) {
        appliedT = s.cmdThrottle;
        appliedS = s.cmdTurn;
      } else if (s.mode == Mode::AUTO) {
        appliedT = fc.throttle;
        appliedS = fc.turn;
      }
    }
    straight.update(dt, im.yawRateDps, appliedT, appliedS, im.ok);

    // One row per GPS fix (or per Nth fix); if the GPS goes silent, one row a second so the gap shows in the data.
    const bool logOn = s.cfg.loggingEnabled && (s.mode != Mode::DISARMED || s.cfg.logAlways);
    if (logOn) {
      if (!logWasOn) {  // logging just started: begin a fresh averaging window
        imuWin.take();
        fixesSinceRow = 0;
        lastRowMs = now;
      }
      bool due = false;
      if (newFix) due = ++fixesSinceRow >= s.cfg.logEvery;
      else if (now - lastGgaMs >= LOG_HEARTBEAT_MS && now - lastRowMs >= LOG_HEARTBEAT_MS) due = true;
      if (due) {
        LogSample x;
        struct timeval tv;
        gettimeofday(&tv, nullptr);
        x.sec = tv.tv_sec;
        x.usec = (int32_t)tv.tv_usec;
        x.uptimeMs = now;
        x.gps = gp;
        x.imu = im;
        x.win = imuWin.take();
        x.driftValid = straight.valid();
        x.driftDeg = straight.driftDeg();
        x.straightS = straight.straightS();
        x.mode = s.mode == Mode::AUTO ? LogMode::AUTO : (s.mode == Mode::MANUAL ? (s.recording ? LogMode::REC : LogMode::MAN) : LogMode::OFF);
        x.throttle = appliedT;
        x.turn = appliedS;
        x.battKnown = battKnown;
        x.battV = battV;
        x.xteM = fs.xteM;
        x.wp = fs.wpIndex;
        logPush(x);
        fixesSinceRow = 0;
        lastRowMs = now;
      }
    } else {
      imuWin.take();  // nothing is being logged: do not let stale sums build up
    }
    logWasOn = logOn;

    {
      StateLock l;
      g_state.driftValid = straight.valid();
      g_state.driftDeg = straight.driftDeg();
      g_state.straightS = straight.straightS();
      g_state.holdC = hold.correction();
      g_state.holdErrDeg = hold.errorDeg();
      g_state.holdMode = (uint8_t)hold.mode();
      g_state.follow = fs;
      motorsGetApplied(g_state.wheel);
      g_state.recPoints = (uint16_t)pathRecCount();
      if (g_state.benchWheel >= 0 && now >= g_state.benchUntilMs) g_state.benchWheel = -1;
    }
    esp_task_wdt_reset();
  }
}

}  // namespace

void controlStart() {
  esp_task_wdt_config_t wc = {};
  wc.timeout_ms = CONTROL_WDT_S * 1000;
  wc.idle_core_mask = 0;  // only OUR task is watched: a long, legitimate TLS call must not reboot the rover
  wc.trigger_panic = true;
  if (esp_task_wdt_reconfigure(&wc) != ESP_OK) esp_task_wdt_init(&wc);
  xTaskCreatePinnedToCore(controlTask, "control", 8192, nullptr, 3, nullptr, 1);
}

// ---- stand-alone test: public API -------------------------------------------------------------------------------------
void autoTestBoot() {
  Preferences p;
  if (!p.begin("atest", false)) return;
  const uint8_t runs = p.getUChar("runs", 0);
  // Only a real power-on starts it: a crash/brownout reboot, a software restart or an OTA update never does.
  if (runs > 0 && esp_reset_reason() == ESP_RST_POWERON) {
    p.putUChar("runs", (uint8_t)(runs - 1));  // spent BEFORE it starts: a reboot loop cannot repeat the test
    g_at.enable();
    atPublish();
  }
  p.end();
}

bool autoTestBusy() { return atRead().busy; }
const char* autoTestStateName() { return kAtNames[atRead().state < 9 ? atRead().state : 0]; }

uint8_t autoTestLed() {
  switch ((AtState)atRead().state) {
    case AtState::WAIT_READY: return 1;
    case AtState::COUNTDOWN: return 2;
    case AtState::FWD: case AtState::PAUSE_FWD: case AtState::BACK: case AtState::PAUSE_BACK: return 3;
    case AtState::DONE: return 4;
    case AtState::ABORTED: return 5;
    default: return 0;
  }
}

static uint8_t atRunsLeft() {
  Preferences p;
  uint8_t r = 0;
  if (p.begin("atest", true)) {
    r = p.getUChar("runs", 0);
    p.end();
  }
  return r;
}

String autoTestJson() {
  const AtPub p = atRead();
  char b[224];
  snprintf(b, sizeof(b), "{\"state\":\"%s\",\"reason\":\"%s\",\"runs\":%u,\"cycle\":%u,\"leg\":%.0f,\"t\":%.0f,\"cd\":%.0f,\"free\":%lu}",
           kAtNames[p.state < 9 ? p.state : 0], p.reason, (unsigned)atRunsLeft(), (unsigned)p.cycle, (double)p.legS, (double)p.elapsed,
           (double)p.countdown, (unsigned long)(logFreeBytes() / 1024));
  return String(b);
}

bool autoTestSetRuns(int n, String* msg) {
  if (n < 0 || n > 9) {
    *msg = "runs must be 0 to 9";
    return false;
  }
  if (n > 0) {
    // One whole test at the current logging rate, plus the filesystem reserve. If it does not fit, rows would be dropped.
    const RoverState s = stateSnapshot();
    const uint32_t rowsPerS = 5 / (s.cfg.logEvery ? s.cfg.logEvery : 1) + (5 % (s.cfg.logEvery ? s.cfg.logEvery : 1) ? 1 : 0);
    const uint32_t need = (uint32_t)(AUTOTEST_TOTAL_S + 30) * rowsPerS * 180UL + LOG_FS_RESERVE_BYTES;
    if (logFreeBytes() < need) {
      *msg = String("the log flash has ") + (logFreeBytes() / 1024) + " KB free but a whole test needs about " + (need / 1024) +
             " KB: download the old logs and clear them first";
      return false;
    }
  }
  Preferences p;
  if (!p.begin("atest", false)) {
    *msg = "could not save";
    return false;
  }
  p.putUChar("runs", (uint8_t)n);
  p.end();
  *msg = n ? String("armed for the next ") + n + " power-on(s)" : String("auto test is OFF");
  return true;
}

bool autoTestStartNow(String* msg) {
  if (autoTestBusy()) {
    *msg = "already running";
    return false;
  }
  if (stateSnapshot().mode != Mode::DISARMED) {
    *msg = "disarm first";
    return false;
  }
  g_atReqStart = true;
  *msg = "started: waits until the rover is still, then counts down and drives. WHEELS OFF THE GROUND on the bench!";
  return true;
}

void autoTestAbort(const char* why) {
  g_atAbortWhy = why && *why ? why : "stopped by request";
  g_atReqAbort = true;
}
#endif
