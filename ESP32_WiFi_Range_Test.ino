/*
  ESP32 WiFi Range Tester
  -----------------------
  Walk the ESP32 from the ground floor to the 3rd floor and see:
    - Is it still connected to the house WiFi?
    - Live signal strength (RSSI in dBm + %)
    - Quality: EXCELLENT / GOOD / FAIR / WEAK / BAD
    - Rolling average (last 20 s), min / max
    - Per-floor summary (Ground / 1st / 2nd / 3rd) + disconnect count

  OUTPUT
    1) Arduino IDE Serial Monitor @ 115200 baud (one line per second)
       -> type 0,1,2,3 + Enter to set the current floor, r = reset stats
    2) Web page on your phone (same WiFi): http://esp32range.local
       or the IP printed in Serial Monitor. Tap the floor buttons as you move.
    3) Onboard LED (GPIO 2), so you don't need a screen while walking:
         solid ON      = connected, signal OK (FAIR or better)
         slow blink    = connected, but WEAK / BAD signal
         fast blink    = NOT connected (lost WiFi)

  Board: any ESP32 dev board (ESP32 Arduino core 2.x or 3.x)
*/

#include <WiFi.h>
#include <WebServer.h>
#include <ESPmDNS.h>

// ====== CHANGE THESE ======
const char* WIFI_SSID = "YOUR_WIFI_NAME";
const char* WIFI_PASS = "YOUR_WIFI_PASSWORD";
// ==========================

const char* MDNS_NAME   = "esp32range";   // -> http://esp32range.local
const int   LED_PIN     = 2;              // onboard LED on most dev boards
const int   AVG_WINDOW  = 20;             // rolling average over last 20 samples (1 sample/s)
const unsigned long SAMPLE_MS = 1000;

WebServer server(80);

// ---- rolling window ----
int samples[AVG_WINDOW];
int sampleCount = 0, sampleIdx = 0;

// ---- per-floor stats ----
const char* FLOORS[] = {"Ground", "1st", "2nd", "3rd"};
const int NUM_FLOORS = 4;
struct FloorStats { long sum; uint32_t n; int minR; int maxR; uint32_t drops; };
FloorStats fstats[NUM_FLOORS];
int curFloor = 0;

// ---- disconnect log ----
struct DropEvent { unsigned long t; int floor; int lastRssi; unsigned long downFor; };
const int LOG_SIZE = 10;
DropEvent dropLog[LOG_SIZE];
int logCount = 0;

bool wasConnected = false;
uint32_t totalDrops = 0;
unsigned long lastSample = 0, lastLed = 0, lastReconnectTry = 0;
unsigned long connectedSince = 0, disconnectedSince = 0;
int lastRssi = -100;
bool ledState = false;
bool mdnsStarted = false;

// ---------- helpers ----------
const char* quality(int r) {
  if (r >= -55) return "EXCELLENT";
  if (r >= -65) return "GOOD";
  if (r >= -72) return "FAIR";
  if (r >= -80) return "WEAK";
  return "BAD";
}
const char* verdict(int r) {
  if (r >= -72) return "Reliable";
  if (r >= -80) return "Usable but may drop";
  return "Not reliable";
}
int toPercent(int r) { return constrain(2 * (r + 100), 0, 100); }

int rollingAvg() {
  if (sampleCount == 0) return 0;
  long s = 0;
  for (int i = 0; i < sampleCount; i++) s += samples[i];
  return (int)(s / sampleCount);
}

void resetStats() {
  for (int i = 0; i < NUM_FLOORS; i++) fstats[i] = {0, 0, 0, 0, 0};
  sampleCount = sampleIdx = 0;
  logCount = 0;
  totalDrops = 0;
}

void setFloor(int f) {
  if (f < 0 || f >= NUM_FLOORS) return;
  curFloor = f;
  sampleCount = sampleIdx = 0;   // fresh rolling average for the new spot
  Serial.printf("\n>>> Floor set to: %s\n\n", FLOORS[f]);
}

// ---------- web page ----------
const char PAGE[] PROGMEM = R"rawliteral(
<!DOCTYPE html><html><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>ESP32 WiFi Range Test</title>
<style>
 body{font-family:system-ui,Arial;background:#111;color:#eee;margin:0;padding:14px;max-width:520px;margin:auto}
 h2{margin:4px 0 12px;font-size:20px}
 .card{background:#1d1d1d;border-radius:12px;padding:14px;margin-bottom:12px}
 .big{font-size:52px;font-weight:700;line-height:1}
 .q{font-size:22px;font-weight:700;margin-top:6px}
 .bar{height:14px;background:#333;border-radius:7px;overflow:hidden;margin-top:10px}
 .fill{height:100%;width:0;transition:width .4s}
 .row{display:flex;justify-content:space-between;margin:4px 0;color:#bbb}
 .btns{display:flex;gap:8px;flex-wrap:wrap}
 button{flex:1;padding:12px;border:0;border-radius:8px;background:#333;color:#eee;font-size:15px}
 button.on{background:#2b7cff}
 table{width:100%;border-collapse:collapse;font-size:14px}
 td,th{padding:6px 4px;text-align:left;border-bottom:1px solid #333}
 #status{font-weight:700}
 .small{font-size:13px;color:#888}
</style></head><body>
<h2>ESP32 WiFi Range Test</h2>

<div class="card">
 <div id="status">Connecting…</div>
 <div class="big"><span id="rssi">--</span> <span style="font-size:22px">dBm</span></div>
 <div class="q" id="q">--</div>
 <div class="bar"><div class="fill" id="fill"></div></div>
 <div class="row"><span>Signal</span><span id="pct">--</span></div>
 <div class="row"><span>Avg (last 20 s)</span><span id="avg">--</span></div>
 <div class="row"><span>Verdict</span><span id="verdict">--</span></div>
 <div class="row"><span>Connected for</span><span id="up">--</span></div>
 <div class="row"><span>Total drops</span><span id="drops">--</span></div>
 <div class="small" id="net"></div>
</div>

<div class="card">
 <div style="margin-bottom:8px">I am now on:</div>
 <div class="btns" id="btns"></div>
</div>

<div class="card">
 <b>Per-floor summary</b>
 <table><thead><tr><th>Floor</th><th>Avg</th><th>Min</th><th>Max</th><th>Quality</th><th>Drops</th></tr></thead>
 <tbody id="tbl"></tbody></table>
 <div style="margin-top:10px"><button onclick="fetch('/reset')">Reset all stats</button></div>
</div>

<div class="card">
 <b>Disconnect log</b>
 <div id="log" class="small">No drops yet 👍</div>
</div>

<script>
const FL=["Ground","1st","2nd","3rd"];
const COL={EXCELLENT:"#22c55e",GOOD:"#84cc16",FAIR:"#eab308",WEAK:"#f97316",BAD:"#ef4444"};
let cur=-1;
function btns(){document.getElementById('btns').innerHTML=FL.map((f,i)=>
 `<button class="${i==cur?'on':''}" onclick="fetch('/floor?f=${i}');cur=${i};btns()">${f}</button>`).join('');}
function fmt(s){let m=Math.floor(s/60);return m?`${m}m ${s%60}s`:`${s}s`;}
async function tick(){
 try{
  const r=await fetch('/data',{cache:'no-store'});const d=await r.json();
  const st=document.getElementById('status');
  st.textContent=d.connected?`✅ CONNECTED to ${d.ssid}`:'❌ NOT CONNECTED';
  st.style.color=d.connected?'#22c55e':'#ef4444';
  document.getElementById('rssi').textContent=d.rssi;
  const q=document.getElementById('q');q.textContent=d.q;q.style.color=COL[d.q];
  const f=document.getElementById('fill');f.style.width=d.pct+'%';f.style.background=COL[d.q];
  document.getElementById('pct').textContent=d.pct+' %';
  document.getElementById('avg').textContent=d.avg+' dBm ('+d.avgq+')';
  document.getElementById('verdict').textContent=d.verdict;
  document.getElementById('up').textContent=fmt(d.up);
  document.getElementById('drops').textContent=d.drops;
  document.getElementById('net').textContent=`IP ${d.ip} · Channel ${d.ch}`;
  if(cur!=d.floor){cur=d.floor;btns();}
  document.getElementById('tbl').innerHTML=d.floors.map(x=>x.n?
   `<tr><td>${x.name}</td><td>${x.avg}</td><td>${x.min}</td><td>${x.max}</td><td style="color:${COL[x.q]}">${x.q}</td><td>${x.drops}</td></tr>`:
   `<tr><td>${x.name}</td><td colspan="5" class="small">not tested yet</td></tr>`).join('');
  document.getElementById('log').innerHTML=d.log.length?d.log.map(e=>
   `⚠️ at ${fmt(e.t)} on ${e.floor} — last RSSI ${e.last} dBm, down ${e.down}s`).join('<br>'):'No drops yet 👍';
 }catch(e){
  const st=document.getElementById('status');
  st.textContent='❌ ESP32 unreachable — it probably lost WiFi (check LED: fast blink)';
  st.style.color='#ef4444';
 }
}
btns();tick();setInterval(tick,1000);
</script></body></html>
)rawliteral";

void handleRoot() { server.send_P(200, "text/html", PAGE); }

void handleData() {
  bool c = WiFi.status() == WL_CONNECTED;
  int avg = sampleCount ? rollingAvg() : lastRssi;
  String j = "{";
  j += "\"connected\":" + String(c ? "true" : "false");
  j += ",\"rssi\":" + String(lastRssi);
  j += ",\"pct\":" + String(toPercent(lastRssi));
  j += ",\"q\":\"" + String(quality(lastRssi)) + "\"";
  j += ",\"avg\":" + String(avg);
  j += ",\"avgq\":\"" + String(quality(avg)) + "\"";
  j += ",\"verdict\":\"" + String(verdict(avg)) + "\"";
  j += ",\"floor\":" + String(curFloor);
  j += ",\"ssid\":\"" + WiFi.SSID() + "\"";
  j += ",\"ip\":\"" + WiFi.localIP().toString() + "\"";
  j += ",\"ch\":" + String(WiFi.channel());
  j += ",\"up\":" + String(c ? (millis() - connectedSince) / 1000 : 0);
  j += ",\"drops\":" + String(totalDrops);
  j += ",\"floors\":[";
  for (int i = 0; i < NUM_FLOORS; i++) {
    FloorStats& s = fstats[i];
    int a = s.n ? (int)(s.sum / (long)s.n) : 0;
    if (i) j += ",";
    j += "{\"name\":\"" + String(FLOORS[i]) + "\",\"n\":" + String(s.n) +
         ",\"avg\":" + String(a) + ",\"min\":" + String(s.minR) +
         ",\"max\":" + String(s.maxR) + ",\"q\":\"" + String(quality(a)) +
         "\",\"drops\":" + String(s.drops) + "}";
  }
  j += "],\"log\":[";
  for (int i = 0; i < logCount; i++) {
    if (i) j += ",";
    j += "{\"t\":" + String(dropLog[i].t / 1000) + ",\"floor\":\"" + String(FLOORS[dropLog[i].floor]) +
         "\",\"last\":" + String(dropLog[i].lastRssi) + ",\"down\":" + String(dropLog[i].downFor / 1000) + "}";
  }
  j += "]}";
  server.send(200, "application/json", j);
}

void handleFloor() {
  if (server.hasArg("f")) setFloor(server.arg("f").toInt());
  server.send(200, "text/plain", "ok");
}

void handleReset() {
  resetStats();
  Serial.println("\n>>> Stats reset\n");
  server.send(200, "text/plain", "ok");
}

// ---------- setup ----------
void setup() {
  Serial.begin(115200);
  delay(500);
  pinMode(LED_PIN, OUTPUT);
  resetStats();

  Serial.println("\n=== ESP32 WiFi Range Tester ===");
  Serial.printf("Connecting to \"%s\" ...\n", WIFI_SSID);

  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false);          // steadier RSSI readings
  WiFi.setAutoReconnect(true);
  WiFi.begin(WIFI_SSID, WIFI_PASS);

  unsigned long t0 = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - t0 < 20000) {
    digitalWrite(LED_PIN, !digitalRead(LED_PIN));
    delay(150);
    Serial.print(".");
  }
  Serial.println();

  server.on("/", handleRoot);
  server.on("/data", handleData);
  server.on("/floor", handleFloor);
  server.on("/reset", handleReset);
  server.begin();

  Serial.println("Serial commands: 0=Ground 1=1st 2=2nd 3=3rd  r=reset stats");
}

// ---------- loop ----------
void loop() {
  server.handleClient();
  unsigned long now = millis();

  // --- Serial commands ---
  while (Serial.available()) {
    char ch = Serial.read();
    if (ch >= '0' && ch <= '3') setFloor(ch - '0');
    else if (ch == 'r' || ch == 'R') { resetStats(); Serial.println("\n>>> Stats reset\n"); }
  }

  // --- sample once per second ---
  if (now - lastSample >= SAMPLE_MS) {
    lastSample = now;
    bool c = WiFi.status() == WL_CONNECTED;

    if (c && !wasConnected) {                       // just (re)connected
      connectedSince = now;
      if (disconnectedSince && logCount > 0) dropLog[logCount - 1].downFor = now - disconnectedSince;
      disconnectedSince = 0;
      Serial.printf("\n*** CONNECTED  IP: %s   Open http://%s.local or http://%s\n\n",
                    WiFi.localIP().toString().c_str(), MDNS_NAME, WiFi.localIP().toString().c_str());
      if (!mdnsStarted) mdnsStarted = MDNS.begin(MDNS_NAME);
    }
    if (!c && wasConnected) {                       // just dropped
      totalDrops++;
      fstats[curFloor].drops++;
      disconnectedSince = now;
      if (logCount == LOG_SIZE) { for (int i = 1; i < LOG_SIZE; i++) dropLog[i - 1] = dropLog[i]; logCount--; }
      dropLog[logCount++] = {now, curFloor, lastRssi, 0};
      Serial.printf("\n!!! WIFI LOST on %s floor (last RSSI %d dBm)\n\n", FLOORS[curFloor], lastRssi);
    }
    wasConnected = c;

    if (c) {
      int r = WiFi.RSSI();
      lastRssi = r;
      samples[sampleIdx] = r;
      sampleIdx = (sampleIdx + 1) % AVG_WINDOW;
      if (sampleCount < AVG_WINDOW) sampleCount++;

      FloorStats& s = fstats[curFloor];
      if (s.n == 0) { s.minR = r; s.maxR = r; }
      s.sum += r; s.n++;
      if (r < s.minR) s.minR = r;
      if (r > s.maxR) s.maxR = r;

      int avg = rollingAvg();
      Serial.printf("[%-6s] CONNECTED | RSSI %4d dBm (%3d%%) %-9s | Avg %4d dBm %-9s -> %s | Min %d Max %d | Drops %lu\n",
                    FLOORS[curFloor], r, toPercent(r), quality(r), avg, quality(avg), verdict(avg),
                    s.minR, s.maxR, (unsigned long)totalDrops);
    } else {
      Serial.printf("[%-6s] NOT CONNECTED (down %lus) - retrying...\n",
                    FLOORS[curFloor], disconnectedSince ? (now - disconnectedSince) / 1000 : 0);
      if (now - lastReconnectTry > 10000) { lastReconnectTry = now; WiFi.reconnect(); }
    }
  }

  // --- LED status ---
  bool c = WiFi.status() == WL_CONNECTED;
  if (!c) {                                         // fast blink = disconnected
    if (now - lastLed > 150) { lastLed = now; ledState = !ledState; }
  } else if (lastRssi < -72) {                      // slow blink = weak
    if (now - lastLed > 700) { lastLed = now; ledState = !ledState; }
  } else {
    ledState = true;                                // solid = good
  }
  digitalWrite(LED_PIN, ledState);
}
