# 5a 模擬開閘警號

這份是 experiment **5a**：閘門磁石離開會響警號；用八達通（RFID key）開就唔會響。

板：ESP32-WROOM-32 38-pin，插在 Goouuu ESP32S 38P 擴展板。  
上傳線插 **ESP32 模組本身的 Micro-USB**。擴展板的 USB 同 DC 座只供電，傳唔到程式。

## 點運作

開機時把閘打開（磁石離開傳感器），程式記住 49E 的靜止電壓。之後合閘，磁石靠近傳感器。

| 情況 | 三粒 LED（GPIO18 / 13 / 4） | 喇叭 | 說明 |
| --- | --- | --- | --- |
| 閘合上（有磁石） | 熄 | 停 | 安全。亦會清走 key 同警號 |
| 拍八達通之後再開閘 | 熄 | 播一次 `octopus.mp3`（拍卡時） | 安靜開閘，無警號 |
| 冇拍卡就開閘（磁石離開） | 三粒一齊亮 | 循環播 `error.mp3` | 警號 |
| 警號期間再拍八達通 | 熄 | 改播一次 `octopus.mp3` | 即刻解除警號 |

磁石要連續約 2 次掃描（約 0.4 秒）都離開，先當開閘，避免讀數跳一下誤報。

## 腳位一覽

| 功能 | GPIO（黃針） | 備註 |
| --- | --- | --- |
| LED 1 | 18 | 紅線接黃針，黑線接 GND |
| LED 2 | 13 | 同上 |
| LED 3 | 4 | 同上 |
| 49E OUT | 34 | 霍爾只接 3.3V |
| MAX98357A LRC | 33 | |
| MAX98357A BCLK | 25 | |
| MAX98357A DIN | 26 | |
| RC522 RST | 16 | 讀卡器只接 3.3V |
| RC522 SDA / SS | 5 | |
| RC522 SCK | 17 | |
| RC522 MOSI | 23 | |
| RC522 MISO | 19 | |

## 接線

擴展板跳線撥在 **5V**。黃針是 GPIO，黑 G 是 GND。紅針 5V 唔好接 49E 或 RC522。

### 三粒 5V LED

各粒內置電阻，唔使另外加電阻。紅線接 GPIO 黃針，黑線接黑色 GND。

| LED | 紅線 | 黑線 |
| --- | --- | --- |
| LED 1 | P18 黃色（GPIO18） | 黑色 GND |
| LED 2 | P13 黃色（GPIO13） | 黑色 GND |
| LED 3 | P4 黃色（GPIO4） | 黑色 GND |

唔好接紅色 5V 針：5V 倒灌會燒 ESP32 腳。

### 閘門 49E 霍爾

合閘時把磁石固定喺傳感器前面。開閘就帶走磁石。

| 49E | 接到 |
| --- | --- |
| VCC | 3V3 |
| GND | 黑 G |
| OUT | P34 黃色（GPIO34） |

有字一面朝向磁石。GPIO34 是 ADC1 input-only，只可以做輸入。

### MAX98357A 喇叭

`GAIN` 同 `SD` 留空。

| MAX98357A | ESP32 |
| --- | --- |
| LRC | GPIO33 |
| BCLK | GPIO25 |
| DIN | GPIO26 |
| VIN | 5V |
| GND | 黑 G |
| 喇叭兩端 | 模組的喇叭端子 |

### RC522 八達通 key

**只可以接 3.3V。** `IRQ` 留空。

| RC522 | ESP32 |
| --- | --- |
| 3.3V | 3V3 |
| GND | 黑 G |
| RST | GPIO16 |
| SDA / SS | GPIO5 |
| SCK | GPIO17 |
| MOSI | GPIO23 |
| MISO | GPIO19 |

## 試機步驟

1. 開機前先開閘（磁石離開）。序列埠 115200，應見 `5a gate alarm. Calibrating.` 同 `idle hall:…`。
2. 合閘：序列埠見 `gate:closed`。三粒 LED 應熄。
3. 直接開閘：`gate open ALARM`，三粒 LED 亮，喇叭循環播警號。
4. 合閘熄警號。再拍八達通（見 `key armed quiet-open`），然後開閘：應見 `gate open quiet key`，無燈無警號。

上傳：

```bash
git checkout cursor/5a-gate-alarm-7a30
pio run -t upload --upload-port 上次成功的USB埠
```

Mac 上列埠：

```bash
ls /dev/cu.usb*
```

## 音效

建置前 `embed_crossing.py` 會把 MP3 寫進程式。唔好手改 `src/crossing_mp3.h`。

| 檔案 | 何時播 |
| --- | --- |
| `audio/error.mp3` | 非法開閘時循環作警號 |
| `audio/octopus.mp3` | 拍八達通確認／解除 |
| `audio/crossing.mp3` | 這實驗唔用，但仍會一齊嵌入 |

## 程式

行為同腳位常數在 `src/main.cpp` 開頭。PlatformIO 環境是 `esp32dev`，`espressif32@7.1.3`，Arduino framework。
