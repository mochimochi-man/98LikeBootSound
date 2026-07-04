#include <driver/i2s.h>

// ==================== ピン定義 ====================
// ESP32S3 DevKit 想定。お使いのボードに合わせて変更してください。
#define PIN_BCLK      1    // MAX98357A BCLK
#define PIN_LRC       0    // MAX98357A LRC (WS)
#define PIN_DIN       2    // MAX98357A DIN
#define PIN_SD_MODE   -1    // MAX98357A SD_MODE (HIGH=動作, LOW=シャットダウン)
#define PIN_BUTTON    3    // タクトスイッチ (GPIO9 - GND間、内部プルアップ使用)

// ==================== 音響仕様 ====================
//   周波数: 「ピ」2000.0Hz/「ポ」1000.0Hz (正確に1オクターブ、誤差0.1Hz未満)
//   時間長: 「ピ」と「ポ」は等しくない。「ポ」の方が長い。
//             高速側(80286/10MHz相当): ピ約131ms / ポ約201ms
//             低速側(V30/8MHz相当)  : ピ約213ms / ポ約247ms
//   両音色は無音区間を挟まず連続(周波数が瞬時に切り替わる)。
#define CLOCK_MODE_FAST 0  // 80286/10MHz相当
#define CLOCK_MODE_SLOW 1  // V30/8MHz相当
#define CLOCK_MODE      CLOCK_MODE_SLOW  // どちらを使うか選択

#if CLOCK_MODE == CLOCK_MODE_FAST
  #define DURATION_PI_MS 131
  #define DURATION_PO_MS 201
#else
  #define DURATION_PI_MS 213
  #define DURATION_PO_MS 247
#endif

#define SAMPLE_RATE   44100
#define FREQ_PI       2000  // 「ピ」
#define FREQ_PO       1000  // 「ポ」
#define AMPLITUDE     4000  // 音量 (0〜32767)。音割れする場合はここを下げる

#define ENABLE_EDGE_SMOOTH 1  // 矩形波エッジ整形ON/OFF（0で無効化して切り分け可能）
#define EDGE_RAMP_SAMPLES  4  // ランプ長（約0.09ms。2000Hzの半周期11サンプルより十分短い）
#define DEBUG_AUDIO_STATS  0  // playPipo()内の要所でバッファのmin/max等をSerial出力（切り分け用）

void setup() {
  Serial.begin(115200);
  delay(3000);

  Serial.println();
  Serial.println("ESP32 Series Micro Computer");
  Serial.println();

  pinMode(PIN_BUTTON, INPUT_PULLUP);

  // SD_MODE を LOW にしてから I2S を初期化（電源投入ノイズ防止）
  pinMode(PIN_SD_MODE, OUTPUT);
  digitalWrite(PIN_SD_MODE, LOW);

  if (!initI2S()) {
    Serial.println("I/O ERROR : I2S initialization failed");
    while (1) delay(100);
  }

  // I2S 準備完了後、アンプを有効化
  digitalWrite(PIN_SD_MODE, HIGH);
  delay(50);

  // ITFビープ「ピポ」
  playPipo();

  // ===== MS-DOS風起動バナー =====
  Serial.println("ESP-DOS ﾊﾞｰｼﾞｮﾝ 3.20E");
  Serial.println("Copyleft (C) 1987,2016 Fictitous Corporation / Detarame Corporation");
  Serial.println();
  Serial.println("標準 I2S ﾄﾞﾗｲﾊﾞを組み込みました。");
  Serial.println();
  Serial.println("Command ﾊﾞｰｼﾞｮﾝ 3.20E");
  Serial.println();
  Serial.print("A>");
}

void loop() {
  // タクトスイッチ押下で再生（プルアップなので押下時 LOW、簡易デバウンス付き）
  static bool lastState = HIGH;
  bool state = digitalRead(PIN_BUTTON);
  if (lastState == HIGH && state == LOW) {
    delay(20); // デバウンス
    if (digitalRead(PIN_BUTTON) == LOW) {
      Serial.println("pipo");
      playPipo();
      Serial.println("音を鳴らしました");
      Serial.print("A>");
    }
  }
  lastState = state;
}

// ==================== I2S 初期化 ====================
bool initI2S() {
  i2s_config_t cfg = {
    .mode = (i2s_mode_t)(I2S_MODE_MASTER | I2S_MODE_TX),
    .sample_rate = SAMPLE_RATE,
    .bits_per_sample = I2S_BITS_PER_SAMPLE_16BIT,
    .channel_format = I2S_CHANNEL_FMT_ONLY_LEFT,
    .communication_format = I2S_COMM_FORMAT_STAND_I2S,
    .intr_alloc_flags = ESP_INTR_FLAG_LEVEL1,
    .dma_buf_count = 4,
    .dma_buf_len = 256,
    .use_apll = false,
    .tx_desc_auto_clear = true,
    .fixed_mclk = 0
  };

  i2s_pin_config_t pins = {
    .bck_io_num = PIN_BCLK,
    .ws_io_num = PIN_LRC,
    .data_out_num = PIN_DIN,
    .data_in_num = I2S_PIN_NO_CHANGE
  };

  if (i2s_driver_install(I2S_NUM_0, &cfg, 0, NULL) != ESP_OK) return false;
  if (i2s_set_pin(I2S_NUM_0, &pins) != ESP_OK) return false;
  i2s_zero_dma_buffer(I2S_NUM_0);
  return true;
}

// ==================== 矩形波生成（位相アキュムレータ方式） ====================
// "サンプル数 = SAMPLE_RATE/freq" の整数除算で生成すると周波数に誤差が出る
// （例: 44100/2000=22 のため実際は2004.5Hzになる）。
// 位相を浮動小数点で累積し、0.5を境に極性を切り替えることで
// 目的周波数からのズレを最小化する。
static void genSquareWave(int16_t *out, int nSamples, double freq, double *phase) {
  double phaseInc = freq / SAMPLE_RATE;
  for (int i = 0; i < nSamples; i++) {
    out[i] = (*phase < 0.5) ? AMPLITUDE : -AMPLITUDE;
    *phase += phaseInc;
    if (*phase >= 1.0) *phase -= 1.0;
  }
}

// ==================== エッジ整形（クリック/ジリジリ感対策） ====================
// バッファ全体にIIRをかける方式だと「本当に無音化していないか」を実機で
// 切り分けにくいため、極性反転の前後数サンプルだけを線形ランプでつなぐ方式に
// 変更。大多数のサンプルは元の矩形波のまま手を加えないので、万一ロジックに
// 不具合があっても音量が全体的に失われるリスクが低い。
#if ENABLE_EDGE_SMOOTH
static void smoothEdges(int16_t *buf, int total) {
  for (int i = 1; i < total; i++) {
    if ((buf[i] >= 0) != (buf[i - 1] >= 0)) {
      int16_t from = buf[i - 1];
      int16_t to   = buf[i];
      int len = EDGE_RAMP_SAMPLES;
      if (i + len > total) len = total - i;
      for (int j = 0; j < len; j++) {
        buf[i + j] = (int16_t)(from + (int32_t)(to - from) * (j + 1) / (len + 1));
      }
      i += len - 1; // ランプ区間は再検出しない
    }
  }
}
#endif

#if DEBUG_AUDIO_STATS
// バッファのmin/max/先頭/中央/末尾サンプルをSerialに出す（切り分け用の一時的な出力）
static void dumpAudioStats(const char *label, int16_t *buf, int total) {
  int16_t mn = buf[0], mx = buf[0];
  for (int i = 0; i < total; i++) {
    if (buf[i] < mn) mn = buf[i];
    if (buf[i] > mx) mx = buf[i];
  }
  Serial.printf("[audio:%s] min=%d max=%d head=%d mid=%d tail=%d\n",
                label, mn, mx, buf[0], buf[total / 2], buf[total - 1]);
}
#endif

// ==================== 「ピポ」再生 ====================
void playPipo() {
  int samplesPi = (SAMPLE_RATE * DURATION_PI_MS) / 1000;
  int samplesPo = (SAMPLE_RATE * DURATION_PO_MS) / 1000;
  int total = samplesPi + samplesPo;

  int16_t *buf = (int16_t*)malloc(total * sizeof(int16_t));
  if (!buf) {
    Serial.println("[ERR] Buffer alloc failed");
    return;
  }

  // 「ピ」2000Hz → 「ポ」1000Hz。
  // 実機は8253が動き続けたまま分周値だけ書き換わるため出力レベルは途切れない。
  // 位相をリセットせず連続させて同じ挙動を再現する（リセットすると
  // 切り替わり点で半周期が欠けてクリックノイズになる）。
  double phase = 0.0;
  genSquareWave(buf, samplesPi, FREQ_PI, &phase);
  genSquareWave(buf + samplesPi, samplesPo, FREQ_PO, &phase);

#if DEBUG_AUDIO_STATS
  dumpAudioStats("raw", buf, total);
#endif

#if ENABLE_EDGE_SMOOTH
  smoothEdges(buf, total);
  #if DEBUG_AUDIO_STATS
  dumpAudioStats("smoothed", buf, total);
  #endif
#endif

  // 終端フェード（約3ms）。矩形波は±AMPLITUDEのまま終わるので、
  // そのまま無音に落とすとプチノイズになる。実機のブザーOFF後の
  // スピーカー自然減衰に相当する短い減衰を掛ける。
  int fadeSamples = (SAMPLE_RATE * 3) / 1000;
  for (int i = 0; i < fadeSamples; i++) {
    int idx = total - fadeSamples + i;
    buf[idx] = (int16_t)((int32_t)buf[idx] * (fadeSamples - 1 - i) / fadeSamples);
  }

#if DEBUG_AUDIO_STATS
  dumpAudioStats("faded", buf, total);
#endif

  // I2S 出力
  size_t written;
  i2s_write(I2S_NUM_0, buf, total * sizeof(int16_t), &written, portMAX_DELAY);

  // 終了後ゼロ埋め（ブチッと切れるノイズ防止）
  int16_t zero[64] = {0};
  i2s_write(I2S_NUM_0, zero, sizeof(zero), &written, portMAX_DELAY);

  free(buf);
}