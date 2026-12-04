# 5a 模擬開閘警號

這份是 experiment **5a**：閘門磁石離開會響警號；用八達通（RFID key）開就唔會響。

腳位跟 **gp1–gp6 共用板** 同一套零件接法，唔好抄 `main`。

板：ESP32-WROOM-32 38-pin，插在 Goouuu ESP32S 38P 擴展板。  
上傳線插 **ESP32 模組本身的 Micro-USB**。擴展板的 USB 同 DC 座只供電，傳唔到程式。

## 零件

| 零件 | 數量 | 備註 |
| --- | --- | --- |
| ESP32-WROOM-32 38-pin | 1 | 已插在擴展板 |
| Goouuu ESP32S 38P 擴展板 | 1 | 跳線撥在 5V |
| 49E | 1 | 閘門磁石，OUT 接 P35（同組別 Hall Z） |
| 5V LED（內置電阻） | 3 | 紅線接 P18、P19、R23 黃色，黑線接 GND |
| MAX98357A | 1 | **VIN 接 5V**（紅針）；信號腳同 gp2/gp6 |
| 喇叭 | 1 | 接模組喇叭端子（由 MAX98357A 以 5V 推動） |
| RC522 | 1 | 同 gp6 讀卡器腳，只可以接 3.3V |
| 杜邦線 | 若干 | |

這實驗沒有：74HC4051、其餘 49E、MOSFET 燈帶、SG90、OLED。

## 點運作

開機時把閘打開（磁石離開傳感器），程式記住 49E 的靜止電壓。之後合閘，磁石靠近傳感器。相差 **250 mV** 或以上就算有磁石。

| 情況 | 三粒 LED（GPIO18 / 19 / 23） | 喇叭 | 說明 |
| --- | --- | --- | --- |
| 閘合上（有磁石） | 熄 | 停 | 安全。亦會清走 key 同警號 |
| 拍八達通之後再開閘 | 三粒一齊**著一下**（約 0.4 秒） | 拍卡時播平時八達通 `octopus.mp3` | 有 key 開閘，無警號聲 |
| 冇拍卡就開閘（磁石離開） | 三粒一齊**閃**（約每秒 2 下） | 循環播 `alarm.mp3` | 警號 |
| 警號期間再拍八達通 | 熄 | 改播一次平時八達通 `octopus.mp3` | 即刻解除警號 |

磁石要連續約 2 次掃描（約 0.4 秒）都離開，先當開閘，避免讀數跳一下誤報。

## 腳位一覽（同 gp 共用）

| 功能 | GPIO | 板上 |
| --- | --- | --- |
| LED 1 | 18 | P18 黃色（同 gp5 LED1） |
| LED 2 | 19 | P19 黃色（同 gp5 LED2） |
| LED 3 | 23 | **R23** 黃色（這實驗無舵機，借用） |
| 49E OUT | 35 | P35 黃色（同組別 Hall Z） |
| MAX98357A LRC | 17 | P17 黃色 |
| MAX98357A BCLK | 16 | P16 黃色 |
| MAX98357A DIN | 4 | P4 黃色 |
| MAX98357A VIN | — | **P4 紅色 5V**（喇叭模組用 5V，唔好接 3.3V） |
| MAX98357A GND | — | P4 黑色 GND |
| RC522 3.3V | — | **靠中的 3.3V**（同 gp6；唔好接紅針 5V） |
| RC522 GND | — | 該 3.3V 下面的黑色 GND |
| RC522 RST | 32 | P32 黃色（同 gp6） |
| RC522 SDA / SS | 26 | P26 黃色（同 gp6） |
| RC522 SCK | 33 | P33 黃色（同 gp6） |
| RC522 MOSI | 25 | P25 黃色（同 gp6） |
| RC522 MISO | 34 | P34 黃色（同 gp6） |
| RC522 IRQ | — | **留空**（同 gp6） |

## 接線

擴展板跳線撥在 **5V**。每一列紅色針都是 5V，黑色針是 GND，黃色針先是 GPIO。

紅色 5V 唔好接 RC522 或 49E。喇叭模組（MAX98357A）`VIN` 就要接紅色 5V。  
最邊那粒 3.3V 供閘門 49E；**靠中那粒 3.3V 只供 RC522**（同 gp6）。

### 三粒 5V LED

跟 `gp5` 兩粒 LED 同一接法，再加第三粒接 R23。各粒內置電阻，唔使另外加電阻。紅線接 GPIO 黃色針，黑線接黑色 GND。

| LED | 紅線 | 黑線 |
| --- | --- | --- |
| LED 1 | P18 黃色（GPIO18） | P18 黑色 GND |
| LED 2 | P19 黃色（GPIO19） | P19 黑色 GND |
| LED 3 | R23 黃色（GPIO23） | R23 黑色 GND |

板上印住 **R23**，冇 P23 這個印。唔好接紅色 5V 針：5V 倒灌會燒 ESP32 腳。

### 閘門 49E 霍爾

合閘時把磁石固定喺傳感器前面。開閘就帶走磁石。腳位同組別霍爾的 **Z（P35）**。

| 49E | 接到 |
| --- | --- |
| VCC | 最邊的 3.3V |
| GND | 該 3.3V 下面的黑色 GND |
| OUT | P35 黃色（GPIO35） |

有字一面朝向磁石。P34 / P35 只可以輸入。P35 係霍爾，唔好當讀卡器腳。

### MAX98357A 喇叭（5V）

同 `gp2` / `gp6`。模組 **VIN 必須接 5V 紅針**，唔好接 3.3V。`GAIN` 同 `SD` 留空。

| MAX98357A | 接到 |
| --- | --- |
| LRC | P17 黃色（GPIO17） |
| BCLK | P16 黃色（GPIO16） |
| DIN | P4 黃色（GPIO4） |
| VIN | **P4 紅色 5V** |
| GND | P4 黑色 GND |
| 喇叭兩端 | 模組的喇叭端子 |

### RC522 RFID（跟 `gp6` 同一插法）

**只可以接 3.3V。** `IRQ` 留空。P35 黃色是霍爾，唔好當讀卡器腳。

P34 同 P35 都只入唔出，所以 RST 唔可以放喺呢兩隻。RST 用 P32 黃色。

| RC522 | 接到 |
| --- | --- |
| 3.3V | 靠中的 3.3V |
| GND | 該 3.3V 下面的黑色 GND |
| RST | P32 黃色（GPIO32） |
| SDA / SS | P26 黃色（GPIO26） |
| SCK | P33 黃色（GPIO33） |
| MOSI | P25 黃色（GPIO25） |
| MISO | P34 黃色（GPIO34） |
| IRQ | 留空 |

## 試機步驟

1. 開機前先開閘（磁石離開）。序列埠 115200，應見 `5a gate alarm. Calibrating.`、`pins led18+19+23 hall35 …`、`sound ready bclk16 lrc17 din4`，同 `idle hall:…`。開機應先播一次八達通 beep（`boot beep octopus`）。
2. 合閘：序列埠見 `gate:closed`。三粒 LED 應熄。
3. 直接開閘：`gate open ALARM blink`，三粒 LED 閃，喇叭循環播警號；序列埠行尾應有 `snd`。
4. 合閘熄警號。再拍八達通（見 `key armed quiet-open`），然後開閘：應見 `gate open key flash`，三粒著一下，無警號聲。

### 有燈無聲

跟 `gp2`/`gp6` 再核對喇叭：

| 檢查 | 應為 |
| --- | --- |
| LRC / BCLK / DIN | P17 / P16 / P4 **黃色**（唔係 main 的 33/25/26） |
| VIN | P4 **紅色 5V** |
| GND | P4 黑色 |
| GAIN、SD | 留空，唔好接地 |
| 喇叭 | 接模組喇叭端子兩端 |

開機連 beep 都冇 → 多數是接線或 VIN 未接 5V。有 beep、開閘無 `snd` → 話我知序列埠輸出。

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
| `audio/alarm.mp3` | 非法開閘時循環作警號（來自上傳的 Alarm 音效，截約 6 秒、無 ID3） |
| `audio/octopus.mp3` | 有 key／拍八達通：平時八達通確認聲 |
| `audio/crossing.mp3` / `audio/error.mp3` | 這實驗唔用，但仍會一齊嵌入 |

## 程式

行為同腳位常數在 `src/main.cpp` 開頭。PlatformIO 環境是 `esp32dev`，`espressif32@7.1.3`，Arduino framework。
