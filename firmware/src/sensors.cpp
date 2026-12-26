#include "sensors.h"

#include <M5Unified.h>
#include <M5_STHS34PF80.h>
#include <VL53L1X.h>
#include <WiFi.h>
#include <Wire.h>
#include <mkcore.h>

// ---- I2C の小道具 -----------------------------------------------------
static int pinYellow = -1, pinWhite = -1;  // Groveの黄(SDA)と白(SCL)

static String issue;            // 使えない理由。なければ ""
static bool   changed = false;  // 役割か理由が変わった(サーバーに知らせる)
[[maybe_unused]] static void setIssue(const char* why) {
  if (issue == why) return;
  issue = why;
  changed = true;
}

static bool present(uint8_t addr) {
  Wire.beginTransmission(addr);
  return Wire.endTransmission() == 0;
}
static bool writeReg(uint8_t addr, uint8_t reg, uint8_t v) {
  Wire.beginTransmission(addr);
  Wire.write(reg);
  Wire.write(v);
  return Wire.endTransmission() == 0;
}
static bool readBytes(uint8_t addr, uint8_t* buf, size_t n) {
  if (Wire.requestFrom(addr, (uint8_t)n) != n) return false;
  for (size_t i = 0; i < n; ++i) buf[i] = Wire.read();
  return true;
}
static bool readReg(uint8_t addr, uint8_t reg, uint8_t* buf, size_t n) {
  Wire.beginTransmission(addr);
  Wire.write(reg);
  return Wire.endTransmission(false) == 0 && readBytes(addr, buf, n);
}

// ---- ENV III : 温度・湿度(SHT30) + 気圧(QMP6988) ----------------------
class EnvSensor : public Sensor {
  static constexpr uint8_t SHT = 0x44, QMP = 0x70;
  mk::Qmp6988Calc calc_;
  bool            hasQmp_ = false, waiting_ = false;

 public:
  const char* role() const override { return "env"; }

  bool begin() override {
    values[0] = {"temp", NAN};
    values[1] = {"hum", NAN};
    values[2] = {"pres", NAN};
    uint8_t cal[25];
    if (present(QMP)) {
      writeReg(QMP, 0xE0, 0xE6);  // リセット
      delay(20);
      writeReg(QMP, 0xE0, 0x00);
      hasQmp_ = readReg(QMP, 0xA0, cal, sizeof(cal));
      if (hasQmp_) {
        calc_.load(cal);
        writeReg(QMP, 0xF1, 0x02);                       // フィルタ係数4
        writeReg(QMP, 0xF4, 0x01 << 5 | 0x04 << 2 | 3);  // 温度x1 気圧x8 連続測定
      }
    }
    count = hasQmp_ ? 3 : 2;
    return present(SHT);
  }

  bool poll() override {
    if (!waiting_) {
      if (!due(980)) return false;
      Wire.beginTransmission(SHT);
      Wire.write(0x24);  // 1回測定・高精度
      Wire.write(0x00);
      if (Wire.endTransmission() != 0) return fail();
      waiting_ = true;
      return false;
    }
    if (!due(20)) return false;  // 測定が終わるのを待つ(最大15ms)
    waiting_ = false;

    uint8_t d[6];
    if (!readBytes(SHT, d, 6) || mk::shtCrc(d, 2) != d[2] || mk::shtCrc(d + 3, 2) != d[5])
      return fail();
    values[0].value = (d[0] << 8 | d[1]) * 175.0f / 65535.0f - 45.0f;
    values[1].value = (d[3] << 8 | d[4]) * 100.0f / 65535.0f;
    if (hasQmp_) {
      uint8_t raw[6];
      values[2].value = readReg(QMP, 0xF7, raw, 6) ? calc_.pascal(raw) / 100.0f : NAN;
    }
    return ok();
  }
};

// ---- ToF4M (VL53L1X) : 距離 -------------------------------------------
class TofSensor : public Sensor {
  VL53L1X tof_;

 public:
  const char* role() const override { return "tof"; }

  bool begin() override {
    values[0] = {"dist", NAN};
    count = 1;
    tof_.setBus(&Wire);
    tof_.setTimeout(100);
    if (!tof_.init()) return false;
    tof_.setDistanceMode(VL53L1X::Long);
    tof_.setMeasurementTimingBudget(50000);
    tof_.startContinuous(100);
    return true;
  }

  bool poll() override {
    if (!due(20)) return false;
    const bool ready = tof_.dataReady();
    if (tof_.last_status != 0) return fail();
    if (!ready) return false;
    const uint16_t mm = tof_.read(false);
    // はかれない(遠すぎる・反射しない)ときは NAN = 「--」にする
    values[0].value = tof_.ranging_data.range_status == VL53L1X::RangeValid ? mm / 10.0f : NAN;
    return ok();
  }
};

// ---- TMOS PIR (STHS34PF80) : 人・動き ---------------------------------
class TmosSensor : public Sensor {
  M5_STHS34PF80 tmos_{};  // 中の _wire が初期化されないライブラリなので {} で0にする。ないとゴミの値を使って落ちる

 public:
  const char* role() const override { return "tmos"; }

  bool begin() override {
    values[0] = {"pir", 0};
    values[1] = {"mot", 0};
    count = 2;
    if (!tmos_.begin(&Wire, STHS34PF80_I2C_ADDRESS, pinYellow, pinWhite)) return false;
    tmos_.setTmosODR(STHS34PF80_TMOS_ODR_AT_8Hz);
    tmos_.setPresenceThreshold(0xC8);  // M5Stack公式サンプルと同じ値
    tmos_.setMotionThreshold(0xC8);
    tmos_.setPresenceHysteresis(0x32);
    tmos_.setMotionHysteresis(0x32);
    return true;
  }

  bool poll() override {
    if (!due(60)) return false;
    sths34pf80_tmos_drdy_status_t ready;
    if (tmos_.getDataReady(&ready) != 0) return fail();
    if (!ready.drdy) return false;
    sths34pf80_tmos_func_status_t st;
    if (tmos_.getStatus(&st) != 0) return fail();
    values[0].value = st.pres_flag;
    values[1].value = st.mot_flag;
    return ok();
  }
};

// ---- 環境光 (BH1750) : 明るさ -----------------------------------------
class LightSensor : public Sensor {
  static constexpr uint8_t ADDR = 0x23;

 public:
  const char* role() const override { return "light"; }

  bool begin() override {
    values[0] = {"lux", NAN};
    count = 1;
    last_ = millis();
    Wire.beginTransmission(ADDR);
    Wire.write(0x10);  // 連続測定・1lx分解能(1回120ms)
    return Wire.endTransmission() == 0;
  }

  bool poll() override {
    if (!due(200)) return false;
    uint8_t d[2];
    if (!readBytes(ADDR, d, 2)) return fail();
    values[0].value = (d[0] << 8 | d[1]) / 1.2f;
    return ok();
  }
};

// ---- 計量ユニット Mini Scales (U177) : 重さ ---------------------------
class ScaleSensor : public Sensor {
  static constexpr uint8_t ADDR = 0x26;

 public:
  const char* role() const override { return "scale"; }

  bool begin() override {
    values[0] = {"wt", NAN};
    count = 1;
    return present(ADDR);
  }

  bool poll() override {
    if (!due(200)) return false;
    uint8_t d[4];
    if (!readReg(ADDR, 0x10, d, 4)) return fail();
    memcpy(&values[0].value, d, 4);
    return ok();
  }

  bool zero() override { return writeReg(ADDR, 0x50, 1); }
};

// ---- ホール (A3144E) : 磁石 -------------------------------------------
// I2Cではないので自動判別できない。信号はGroveの白、磁石が近いとLOW
class HallSensor : public Sensor {
 public:
  const char* role() const override { return "hall"; }

  bool begin() override {
    values[0] = {"mag", 0};
    count = 1;
    pinMode(pinWhite, INPUT_PULLUP);
    return true;
  }

  bool poll() override {
    const float v = digitalRead(pinWhite) == LOW;
    if (v == values[0].value && !due(1000)) return false;
    last_ = millis();
    values[0].value = v;
    return true;
  }
};

// ---- PDMマイク (SPM1423) : 音の大きさ ---------------------------------
// 黄=データ、白=クロック。ESP32-C6 はPDM録音の変換回路がないので使えない
#if !CONFIG_IDF_TARGET_ESP32C6
class MicSensor : public Sensor {
  static constexpr size_t N = 512;  // 16kHzで32ms
  int16_t  buf_[N * 2];              // 左右を交互に
  bool     started_ = false;
  uint32_t heardAt_ = 0, loggedAt_ = 0;

  // ch: 0=左 1=右。音の揺れの大きさの2乗平均
  float power(int ch) const {
    int32_t sum = 0;
    for (size_t i = ch; i < N * 2; i += 2) sum += buf_[i];
    const float mean = (float)sum / N;
    float       sq = 0;
    for (size_t i = ch; i < N * 2; i += 2) sq += (buf_[i] - mean) * (buf_[i] - mean);
    return sq / N;
  }

 public:
  const char* role() const override { return "mic"; }

  bool begin() override {
    values[0] = {"snd", NAN};
    count = 1;
    M5.Speaker.end();  // 録音と同じ回路を使うので止める
    auto cfg = M5.Mic.config();
    cfg.pin_data_in = pinYellow;
    cfg.pin_ws = pinWhite;
    cfg.pin_bck = cfg.pin_mck = -1;
    cfg.use_adc = false;
    cfg.stereo = true;  // マイクが左右どちらに出すかは製品しだいなので、両方きく
    cfg.i2s_port = I2S_NUM_0;  // PDMを扱えるのは0番だけ
    cfg.sample_rate = 16000;
    M5.Mic.config(cfg);
    heardAt_ = millis();
    return M5.Mic.begin();
  }

  bool poll() override {
    if (M5.Mic.isRecording()) return false;
    bool fresh = false;
    if (started_) {
      const float    left = power(0), right = power(1), loud = max(left, right);
      const uint32_t now = millis();
      // つながっていれば静かな部屋でも少しは揺れる。ぴったり動かないのは届いていないしるし
      if (loud > 0.25f) {
        heardAt_ = now;
        setIssue("");
      } else if (now - heardAt_ > 3000) {
        setIssue("マイクから音がとどいていません。ケーブルを奥までさしてください");
      }
      if (now - loggedAt_ >= 5000) {
        loggedAt_ = now;
        Serial.printf("mic: left %.1f right %.1f\n", sqrtf(left), sqrtf(right));
      }
      // 最大音量を0dBとして -70〜0dB を 0〜100 にする。騒音計のdBではなく目安
      const float db = 10.0f * log10f(loud / (32768.0f * 32768.0f) + 1e-10f);
      values[0].value = mk::position(db, -70, 0) * 100;
      fresh = true;
    }
    started_ = M5.Mic.record(buf_, N * 2, 16000, true);
    if (!started_) return fail();
    return fresh && ok();
  }
};
#endif

// ---- 内蔵の加速度センサー : ゆれ --------------------------------------
static float imuPeak = 0, boardPeak = 0, tilt = NAN;  // ImuSensor用 / 本体の情報用

static void readImu() {
  static uint32_t last = 0;
  if (!M5.Imu.isEnabled() || millis() - last < 10) return;
  last = millis();
  float x, y, z;
  if (!M5.Imu.update() || !M5.Imu.getAccel(&x, &y, &z)) return;
  const float g = sqrtf(x * x + y * y + z * z);
  imuPeak = fmaxf(imuPeak, g);
  boardPeak = fmaxf(boardPeak, g);
  if (g > 0.5f) tilt = acosf(constrain(z / g, -1.0f, 1.0f)) * RAD_TO_DEG;  // 0=水平 90=横 180=裏返し
}

class ImuSensor : public Sensor {
 public:
  const char* role() const override { return "imu"; }

  bool begin() override {
    values[0] = {"acc", NAN};
    count = 1;
    return M5.Imu.isEnabled();
  }

  bool poll() override {
    if (!due(200) || imuPeak == 0) return false;
    values[0].value = imuPeak;  // 0.2秒間で一番大きかった値
    imuPeak = 0;
    return true;
  }
};

// ---- 見つける ----------------------------------------------------------
namespace sensors {

static std::unique_ptr<Sensor> sensor;
static String   roleName = "none";
static uint8_t  segAddr = 0, segErrors = 0;
static bool     useI2c = false;
static uint32_t lastScan = 0;

static void setRole(const char* r) {
  if (roleName != r) {
    changed = true;
    Serial.printf("sensor: %s\n", r);
  }
  roleName = r;
}

static bool tryStart(Sensor* s) {
  std::unique_ptr<Sensor> p(s);
  if (!p->begin()) return false;
  sensor = std::move(p);
  setRole(sensor->role());
  return true;
}

// Groveに何がつながっているか、I2Cの番地で判別する
static bool scan() {
  if (present(0x44)) return tryStart(new EnvSensor);
  if (present(0x29)) return tryStart(new TofSensor);
  if (present(0x5A)) return tryStart(new TmosSensor());
  if (present(0x23)) return tryStart(new LightSensor);
  if (present(0x26)) return tryStart(new ScaleSensor);
  for (uint8_t a = 0x30; a <= 0x3F; ++a) {  // 7セグはスイッチで番地が変わる
    if (!present(a)) continue;
    segAddr = a;
    segErrors = 0;
    sensor.reset();
    setRole("seg");
    return true;
  }
  return false;
}

// 何もつながっていないとき
static void fallback() {
  sensor.reset();
  segAddr = 0;
  if (!tryStart(new ImuSensor)) setRole(M5.Display.width() > 64 ? "display" : "none");
}

void begin() {
  pinYellow = M5.getPin(m5::pin_name_t::port_a_sda);
  pinWhite = M5.getPin(m5::pin_name_t::port_a_scl);

  const String& want = config.role;
  if (want == "hall") {
    tryStart(new HallSensor);
  } else if (want == "mic") {
#if CONFIG_IDF_TARGET_ESP32C6
    issue = "NanoC6ではマイクが使えません。ほかのマイコンにつないでください";
#else
    if (!tryStart(new MicSensor)) issue = "マイクを開始できませんでした";
#endif
  } else if (want == "imu") {
    if (!tryStart(new ImuSensor)) issue = "このマイコンには加速度センサーがありません";
  } else if (want == "display") {
    setRole("display");
  } else {
    useI2c = true;
    Wire.begin(pinYellow, pinWhite, 100000);
    Wire.setTimeOut(50);
    delay(100);  // センサーの起動を待つ
    if (!scan()) fallback();
  }
  changed = true;
}

bool poll() {
  // 抜かれたら外して、さしたら見つける(電源を入れたままでOK)
  if (useI2c) {
    if (sensor && sensor->errors >= 5) fallback();
    if (segAddr && segErrors >= 5) fallback();
    const bool idle = !segAddr && (!sensor || roleName == "imu");
    if (idle && millis() - lastScan >= 2000) {
      lastScan = millis();
      const bool found = scan();
      // さしても見つからないときの手がかり。様子が変わったときだけ出す
      Wire.beginTransmission(0x44);
      const uint8_t  err = found ? 0 : Wire.endTransmission();
      const uint32_t took = millis() - lastScan;
      static int     lastState = -1;
      const int      state = err * 10 + (took > 150);
      if (!found && state != lastState) Serial.printf("scan: none (err %u, %u ms)\n", err, (unsigned)took);
      lastState = state;
    }
  }
  return sensor && sensor->poll();
}

static std::vector<Reading> boardValues;
const std::vector<Reading>& board() { return boardValues; }

bool pollBoard() {
  readImu();
  static uint32_t last = 0;
  if (millis() - last < 1000) return false;
  last = millis();
  boardValues.clear();
  if (boardPeak > 0) {
    if (roleName != "imu") boardValues.push_back({"acc", boardPeak});
    boardValues.push_back({"tilt", tilt});
  }
  boardPeak = 0;
  const int bat = M5.Power.getBatteryLevel();  // 電池のないボードでは負の数
  if (bat >= 0 && bat <= 100) boardValues.push_back({"bat", (float)bat});
  boardValues.push_back({"chip", temperatureRead()});
  if (WiFi.status() == WL_CONNECTED) boardValues.push_back({"rssi", (float)WiFi.RSSI()});
  return true;
}

const char* role() { return roleName.c_str(); }
const char* problem() { return issue.c_str(); }
Sensor*     current() { return sensor.get(); }
bool        hasSegDisplay() { return segAddr != 0; }

bool roleChanged() {
  const bool c = changed;
  changed = false;
  return c;
}

void segWrite(const char* text) {
  if (!segAddr) return;
  Wire.beginTransmission(segAddr);
  Wire.write(0x20);  // 「3.14」のような文字列をそのまま表示するレジスタ
  Wire.write((const uint8_t*)text, strlen(text));
  segErrors = Wire.endTransmission() == 0 ? 0 : segErrors + 1;
}

void segBrightness(uint8_t level) {
  if (segAddr) writeReg(segAddr, 0x30, level > 8 ? 8 : level);
}

}  // namespace sensors
