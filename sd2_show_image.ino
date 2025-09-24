#include <ESP8266WiFi.h>
#include <ESP8266HTTPClient.h>
#include <ESP8266WebServer.h>  // 引入 ESP8266WebServer 库
#include <TFT_eSPI.h>
#include <TJpg_Decoder.h>
#include <Ticker.h>
#include <NTPClient.h>
#include <WiFiUdp.h>

#define LCD_BL_PIN 5

String SMOD = "";     //串口数据存储
int LCD_BL_PWM = 30;  //屏幕亮度0-100，默认30

Ticker refreshTicker;
TFT_eSPI tft = TFT_eSPI();

// WiFi 参数
const char* ssid = "MYWIFI";                 // 请替换为你的WiFi名称
const char* password = "12222222";           // 请替换为你的WiFi密码
String imgUrl = "http://cyf.mom/panda.jpg";  // 示例图片URL，改为String方便修改
String currentText = "Hello World";          // 存储当前显示的文本

String loopUrl = "http://cyf.mom/panda.jpg";
unsigned int refreshInterval = 60;  // 刷新间隔
volatile bool needRefresh = false;  // 使用volatile确保在中断和主循环之间正确同步

// NTP 客户端
WiFiUDP ntpUDP;
NTPClient timeClient(ntpUDP, "pool.ntp.org", 8 * 3600);  // NTP服务器地址，UTC+8时区偏移量（秒）

// Web 服务器对象
ESP8266WebServer server(80);  // 监听80端口

// 存储上次刷新图片的时间字符串，用于网页显示
String lastRefreshTimeStr = "Never";
// 存储图片刷新状态
String imageRefreshStatus = "Stopped";  // "Stopped", "Running"

// 函数声明
void handleRoot();
void handleSetBrightness();
void handleSetText();
void handleSetImageUrl();
void handleSetLoopImageUrl();
void handleNotFound();
void showJpegFromUrl(const char* url);  // 提前声明

// --- 回调函数：TJpg_Decoder 解码后调用，用于把像素点画到 TFT ---
bool tft_output(int16_t x, int16_t y, uint16_t w, uint16_t h, uint16_t* bitmap) {
  tft.pushImage(x, y, w, h, bitmap);
  return true;
}

void setup() {
  Serial.begin(115200);
  Serial.println("Serial start...");

  pinMode(LCD_BL_PIN, OUTPUT);
  // 使用 analogWriteRange(1023) 确保 0-1023 的范围
  analogWriteRange(1023);
  analogWrite(LCD_BL_PIN, 1023 - (LCD_BL_PWM * 10));
  Serial.println("Backlight ON");

  tft.init();
  tft.setRotation(0);
  tft.fillScreen(TFT_BLACK);
  tft.setTextSize(2);
  tft.setTextColor(TFT_WHITE);
  tft.setCursor(0, 0);
  tft.println(currentText);  // 显示初始文本
  Serial.println("Hello World printed to TFT");

  tft.setSwapBytes(true);

  Serial.println("Connecting WiFi...");
  tft.println("Connecting WiFi...");
  WiFi.begin(ssid, password);
  while (WiFi.status() != WL_CONNECTED) {
    delay(500);
    Serial.print(".");
    tft.print(".");
  }
  Serial.println("\nWiFi Connected!");
  tft.println("\nWiFi Connected!");
  tft.println("IP: " + WiFi.localIP().toString());

  // 初始化 NTP 客户端并同步时间
  Serial.println("Initializing NTP client...");
  timeClient.begin();
  if (!timeClient.forceUpdate()) {  // 第一次同步时间
    Serial.println("Failed to get initial NTP time.");
  } else {
    Serial.printf("NTP time updated: %s\n", timeClient.getFormattedTime().c_str());
  }

  delay(1000);

  // 初始化 TJpg_Decoder
  TJpgDec.setJpgScale(1);
  TJpgDec.setCallback(tft_output);

  // 配置Web服务器路由
  server.on("/", HTTP_GET, handleRoot);
  server.on("/setBrightness", HTTP_POST, handleSetBrightness);
  server.on("/setText", HTTP_POST, handleSetText);
  server.on("/setImageUrl", HTTP_POST, handleSetImageUrl);
  server.on("/setLoopImageUrl", HTTP_POST, handleSetLoopImageUrl);
  server.on("/setRefreshInterval", HTTP_POST, handleSetRefreshInterval);
  server.onNotFound(handleNotFound);

  server.begin();
  Serial.println("HTTP server started");
  Serial.print("Access webpage at http://");
  Serial.println(WiFi.localIP());
}

// 定时任务回调函数 (中断上下文，应尽量短)
void refreshImage() {
  // 确保 loopUrl 不为空，并且只在主循环中执行实际的下载操作
  if (loopUrl.length() > 0) {
    needRefresh = true;  // 设置标志
  }
}

void Serial_set() {
  String incomingByte = "";
  if (Serial.available() > 0) {
    while (Serial.available() > 0) {
      incomingByte += char(Serial.read());  //读取单个字符值，转换为字符，并按顺序一个个赋值给incomingByte
      delay(2);                             //不能省略，因为读取缓冲区数据需要时间
    }
    incomingByte.trim();  // 移除可能的空白字符
    String text = incomingByte;

    if (SMOD == "1") {
      if (text == "0") {
        SMOD = "";
        Serial.println("已退出输入");
        return;
      }
      Serial.println("输出文本: " + text);
      currentText = text;  // 更新当前文本
      tft.println(currentText);
    } else if (SMOD == "2") {
      if (text == "0") {
        SMOD = "";
        Serial.println("已退出输入");
        return;
      }
      // 下载并显示图片
      Serial.println("显示图片: " + text);
      imgUrl = text;  // 更新图片URL
      showJpegFromUrl(imgUrl.c_str());
    } else if (SMOD == "5") {
      if (text == "0") {
        SMOD = "";
        loopUrl = "";
        refreshTicker.detach();          // 停止定时任务
        imageRefreshStatus = "Stopped";  // 更新状态
        Serial.println("已停止循环显示图片");
        return;
      }
      // 下载并显示图片
      loopUrl = text;  // 将String赋值给String
      showJpegFromUrl(loopUrl.c_str());
      Serial.println("循环显示图片: " + text);
      // 检查是否已经attach，避免重复attach导致问题
      if (!refreshTicker.active()) {
        refreshTicker.attach(refreshInterval, refreshImage);                // 每 refreshInterval 秒刷新一次
        imageRefreshStatus = "Running (" + String(refreshInterval) + "s)";  // 更新状态
      }
    } else if (SMOD == "3") {
      int LCDBL = atoi(text.c_str());
      if (LCDBL >= 0 && LCDBL <= 100) {
        delay(5);
        SMOD = "";
        LCD_BL_PWM = LCDBL;  // 更新亮度值
        Serial.printf("亮度已调整为: ");
        analogWrite(LCD_BL_PIN, 1023 - (LCDBL * 10));
        Serial.println(LCDBL);
        Serial.println("");
      } else {
        Serial.println("亮度调整错误, 请输入 0 - 100");
      }
    } else if (SMOD == "4") {
      int RoSet = atoi(text.c_str());
      if (RoSet >= 0 && RoSet <= 3) {
        SMOD = "";
        tft.setRotation(RoSet);
        tft.fillScreen(TFT_BLACK);
        tft.setCursor(0, 0);
        tft.println(currentText);  // 旋转后重新显示当前文本
        Serial.print("屏幕方向已设置为：");
        Serial.println(RoSet);
      } else {
        Serial.println("屏幕方向值错误, 请输入0-3内的值");
      }
    } else if (text == "9") {
      Serial.println("准备重置...");
      ESP.restart();
    } else if (text == "0") {
      SMOD = "";
      Serial.println("已退出输入");
    } else {
      SMOD = text;  // 将当前输入作为模式
      delay(2);
      if (SMOD == "1")
        Serial.println("请输入要显示的文本: (0 退出)");
      else if (SMOD == "2")
        Serial.println("请输入网络图片的地址: (0 退出)");
      else if (SMOD == "3")
        Serial.println("请输入亮度值: 0 - 100");
      else if (SMOD == "4")
        Serial.println("请输入屏幕方向: 0 - 3");
      else if (SMOD == "5")
        Serial.println("请输入循环显示网络图片的地址: (0 退出)");
      else {
        Serial.println("");
        Serial.println("请输入指令: ");
        Serial.println("1: 显示文本");
        Serial.println("2: 显示网络图片");
        Serial.println("3: 设置亮度");
        Serial.println("4: 设置屏幕方向");
        Serial.println("5: 循环显示网络图片");
        Serial.println("9: 重置");
        Serial.println("0: 退出连续输入");
        Serial.println("");
      }
    }
  }
}

void loop() {
  Serial_set();
  server.handleClient();  // 处理Web服务器请求

  if (needRefresh) {
    needRefresh = false;         // 清除标志
    if (loopUrl.length() > 0) {  // 再次检查URL是否有效
      Serial.println("Ticker triggered: refreshing image from loopUrl");
      showJpegFromUrl(loopUrl.c_str());
      Serial.println("Ticker: refresh done");
    } else {
      Serial.println("Ticker triggered but loopUrl is empty.");
    }
  }
  //timeClient.update(); // 在 loop 中定期更新NTP时间，以保持准确性
}

// 从 URL 下载并显示 JPEG
void showJpegFromUrl(const char* url) {
  if (WiFi.status() != WL_CONNECTED) {
    Serial.println("WiFi not connected, attempting to reconnect...");
    WiFi.begin(ssid, password);
    unsigned long startReconnect = millis();
    while (WiFi.status() != WL_CONNECTED && millis() - startReconnect < 10000) {  // 最多等待10秒
      delay(500);
      Serial.print(".");
    }
    if (WiFi.status() != WL_CONNECTED) {
      Serial.println("\nFailed to reconnect to WiFi. Aborting image download.");
      return;
    }
    Serial.println("\nWiFi reconnected!");
  }

  HTTPClient http;
  http.setTimeout(15000);  // 增加超时时间到15秒
  Serial.print("Attempting to download: ");
  Serial.println(url);

  if (!http.begin(url)) {  // 检查begin是否成功
    Serial.println("HTTP begin failed!");
    return;
  }

  int httpCode = http.GET();
  if (httpCode == HTTP_CODE_OK) {
    WiFiClient* stream = http.getStreamPtr();
    int len = http.getSize();
    Serial.printf("Image size: %d bytes\n", len);

    if (len <= 0) {
      Serial.println("Error: Image size is 0 or negative.");
      http.end();
      return;
    }

    // 分配缓冲区
    // 确保有足够的内存，ESP8266的RAM有限，可能无法一次性加载很大的图片
    // 考虑使用分块读取 if len is too large, or if memory is very tight
    uint8_t* jpgBuffer = (uint8_t*)malloc(len);
    if (!jpgBuffer) {
      Serial.printf("Failed to allocate %d bytes for image buffer. Free heap: %d\n", len, ESP.getFreeHeap());
      http.end();
      return;
    }

    // 下载到内存
    int index = 0;
    // 增加一个超时机制，防止下载卡死
    unsigned long downloadStartTime = millis();
    while (http.connected() && (len > 0 || len == -1)) {  // len == -1 表示未知长度
      if (millis() - downloadStartTime > 20000) {         // 下载超时 20秒
        Serial.println("Image download timed out!");
        free(jpgBuffer);
        http.end();
        return;
      }
      size_t size = stream->available();
      if (size) {
        int c = stream->readBytes(jpgBuffer + index, size);
        index += c;
        if (len > 0) len -= c;
      }
      delay(1);  // 避免堵塞
    }
    Serial.printf("Downloaded %d bytes to buffer.\n", index);

    TJpgDec.setJpgScale(1);
    TJpgDec.setCallback(tft_output);
    tft.fillScreen(TFT_BLACK);  // 清空屏幕

    // 显示图片
    int rc = TJpgDec.drawJpg(0, 0, jpgBuffer, index);
    if (rc != 0) {
      Serial.printf("JPEG decoding failed with error code: %d\n", rc);
    } else {
      Serial.println("JPEG decoded successfully.");
    }

    String formattedTime = timeClient.getFormattedTime();
    Serial.print("Current NTP Time: ");
    Serial.println(formattedTime);
    tft.setCursor(2, 2);
    tft.println(formattedTime);
    lastRefreshTimeStr = formattedTime;

    free(jpgBuffer);
  } else {
    Serial.printf("下载失败, HTTP code: %d\n", httpCode);
    // 打印更多错误信息
    if (httpCode < 0) {
      Serial.println("Possible network error or connection refused.");
    }
    // 可以在这里添加错误图片或文字提示
    tft.printf("Download Failed!\nHTTP Code: %d", httpCode);
  }

  http.end();
}

// 处理根路径请求，显示状态和控制表单
void handleRoot() {
  String html = "<!DOCTYPE html>";
  html += "<html><head><meta charset='utf-8'><title>ESP8266 TFT 管理</title>";
  html += "<meta name='viewport' content='width=device-width, initial-scale=1'>";
  html += "<style>";
  html += "body{font-family: Arial, sans-serif; background-color: #f0f0f0; margin: 0; padding: 20px;}";
  html += "h1{color: #333;}";
  html += ".container{background-color: #fff; padding: 20px; border-radius: 8px; box-shadow: 0 2px 4px rgba(0,0,0,0.1); max-width: 600px; margin: 20px auto;}";
  html += ".status-item{margin-bottom: 10px; border-bottom: 1px solid #eee; padding-bottom: 5px;}";
  html += ".status-label{font-weight: bold; color: #555;}";
  html += ".form-section{margin-top: 20px; padding-top: 15px; border-top: 1px solid #eee;}";
  html += "form{display: flex; flex-direction: column; margin-top: 10px;}";
  html += "label{font-weight: bold; color: #555; margin-bottom: 5px;}";
  html += ".input-group{display: flex; gap: 10px; align-items: center;}";
  html += ".input-group input{flex: 1; padding: 10px; border: 1px solid #ccc; border-radius: 4px; font-size: 16px;}";
  html += ".input-group button{padding: 10px 20px; background-color: #007bff; color: white; cursor: pointer; border: none; border-radius: 4px; font-size: 16px;}";
  html += ".input-group button:hover{background-color: #0056b3;}";
  html += ".input-group button.stop{background-color: #dc3545;}";
  html += ".input-group button.stop:hover{background-color: #a71d2a;}";
  html += "@media (max-width: 480px) { .input-group { flex-direction: column; align-items: stretch; } .input-group button { width: 100%; } }";
  html += "</style>";
  html += "</head><body>";
  html += "<div class='container'>";
  html += "<h1>ESP8266 TFT 管理页面</h1>";

  html += "<div class='form-section'>";
  html += "<h2>控制面板:</h2>";

  html += "<form action='/setBrightness' method='post'>";
  html += "<label for='brightness'>设置亮度 (0-100):</label>";
  html += "<div class='input-group'>";
  html += "<input type='number' id='brightness' name='brightness' min='0' max='100' value='" + String(LCD_BL_PWM) + "'>";
  html += "<button type='submit'>设置亮度</button>";
  html += "</div></form>";

  html += "<form action='/setText' method='post'>";
  html += "<label for='text'>输出文字:</label>";
  html += "<div class='input-group'>";
  html += "<input type='text' id='text' name='text' value='" + currentText + "'>";
  html += "<button type='submit'>显示文字</button>";
  html += "</div></form>";

  html += "<form action='/setImageUrl' method='post'>";
  html += "<label for='imageUrl'>显示图片URL (仅一次):</label>";
  html += "<div class='input-group'>";
  html += "<input type='text' id='imageUrl' name='imageUrl' value='" + imgUrl + "'>";
  html += "<button type='submit'>显示图片</button>";
  html += "</div></form>";

  html += "<form action='/setLoopImageUrl' method='post'>";
  html += "<label for='loopImageUrl'>循环显示图片URL:</label>";
  html += "<div class='input-group'>";
  html += "<input type='text' id='loopImageUrl' name='loopImageUrl' value='" + (loopUrl.length() > 0 ? loopUrl : "") + "'>";
  html += "<button type='submit'>设置循环图片</button>";
  html += "</div></form>";

  html += "<form action='/setRefreshInterval' method='post'>";
  html += "<label for='refreshInterval'>循环间隔 (秒):</label>";
  html += "<div class='input-group'>";
  html += "<input type='text' id='refreshInterval' name='refreshInterval' value='" + String(refreshInterval) + "'>";
  html += "<button type='submit'>设置间隔</button>";
  html += "<button type='submit' name='stopLoop' value='true' class='stop'>停止循环</button>";
  html += "</div></form>";

  html += "</div>";  // End form-section

  html += "<h2>当前状态:</h2>";
  html += "<div class='status-item'><span class='status-label'>IP 地址:</span> " + WiFi.localIP().toString() + "</div>";
  html += "<div class='status-item'><span class='status-label'>当前时间:</span> " + timeClient.getFormattedTime() + "</div>";
  html += "<div class='status-item'><span class='status-label'>图片刷新状态:</span> " + imageRefreshStatus + "</div>";
  html += "<div class='status-item'><span class='status-label'>上次图片刷新时间:</span> " + lastRefreshTimeStr + "</div>";
  html += "<div class='status-item'><span class='status-label'>当前亮度:</span> " + String(LCD_BL_PWM) + " (0-100)</div>";
  html += "<div class='status-item'><span class='status-label'>当前显示文本:</span> " + currentText + "</div>";
  html += "<div class='status-item'><span class='status-label'>当前图片URL:</span> " + imgUrl + "</div>";
  html += "<div class='status-item'><span class='status-label'>循环图片URL:</span> " + (loopUrl.length() > 0 ? loopUrl : "未设置") + "</div>";

  html += "</div>";  // End container
  html += "</body></html>";
  server.send(200, "text/html", html);
}

// 处理设置亮度的请求
void handleSetBrightness() {
  if (server.hasArg("brightness")) {
    int newBrightness = server.arg("brightness").toInt();
    if (newBrightness >= 0 && newBrightness <= 100) {
      LCD_BL_PWM = newBrightness;
      analogWrite(LCD_BL_PIN, 1023 - (LCD_BL_PWM * 10));
      Serial.printf("Web: Brightness set to: %d\n", LCD_BL_PWM);
    } else {
      Serial.println("Web: Invalid brightness value received.");
    }
  }
  server.sendHeader("Location", "/");  // 重定向回根页面
  server.send(303);                    // See Other
}

// 处理设置显示文字的请求
void handleSetText() {
  if (server.hasArg("text")) {
    currentText = server.arg("text");
    tft.println(currentText);
    Serial.println("Web: Display text set to: " + currentText);
  }
  server.sendHeader("Location", "/");
  server.send(303);
}

// 处理设置单次图片URL的请求
void handleSetImageUrl() {
  if (server.hasArg("imageUrl")) {
    imgUrl = server.arg("imageUrl");
    Serial.println("Web: Image URL set to: " + imgUrl);
    showJpegFromUrl(imgUrl.c_str());
    timeClient.update();
  }
  server.sendHeader("Location", "/");
  server.send(303);
}

// 处理设置循环图片URL的请求
void handleSetLoopImageUrl() {
  if (server.hasArg("loopImageUrl")) {
    String newLoopUrl = server.arg("loopImageUrl");
    if (newLoopUrl.length() > 0) {
      loopUrl = newLoopUrl;
      if (!refreshTicker.active()) {
        refreshTicker.attach(refreshInterval, refreshImage);  // 每 refreshInterval 秒刷新一次
      }
      imageRefreshStatus = "Running (" + String(refreshInterval) + "s)";
      Serial.println("Web: Loop image URL set to: " + loopUrl);
      showJpegFromUrl(loopUrl.c_str());  // 立即显示一次
      timeClient.update();
    } else {
      // 如果输入框为空，则停止循环
      loopUrl = "";
      refreshTicker.detach();
      imageRefreshStatus = "Stopped";
      Serial.println("Web: Loop image display stopped (empty URL).");
    }
  }
  server.sendHeader("Location", "/");
  server.send(303);
}

// 处理设置循环显示图片间隔
void handleSetRefreshInterval() {
  if (server.hasArg("stopLoop")) {  // 检查是否请求停止循环
    loopUrl = "";
    refreshTicker.detach();
    imageRefreshStatus = "Stopped";
    Serial.println("Web: Loop image display stopped.");
  } else if (server.hasArg("refreshInterval")) {
    refreshInterval = atoi(server.arg("refreshInterval").c_str());
    Serial.println("Web: refreshInterval set to: " + String(refreshInterval));
    if (loopUrl.length() > 0 && refreshTicker.active()) {
      refreshTicker.detach();
      refreshTicker.attach(refreshInterval, refreshImage);  // 每 refreshInterval 秒刷新一次
      imageRefreshStatus = "Running (" + String(refreshInterval) + "s)";
    }
  }
  server.sendHeader("Location", "/");
  server.send(303);
}

// 处理未找到的请求
void handleNotFound() {
  String message = "File Not Found\n\n";
  message += "URI: ";
  message += server.uri();
  message += "\nMethod: ";
  message += (server.method() == HTTP_GET) ? "GET" : "POST";
  message += "\nArguments: ";
  message += server.args();
  message += "\n";
  for (uint8_t i = 0; i < server.args(); i++) {
    message += " " + server.argName(i) + ": " + server.arg(i) + "\n";
  }
  server.send(404, "text/plain", message);
}
