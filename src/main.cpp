#include <Arduino.h>
#include <ESP8266WiFi.h>
#include <ESP8266WebServer.h>
#include <time.h>
#include <math.h>

const char* WIFI_SSID = "TWOJ_SSID";
const char* WIFI_PASS = "TWOJE_HASLO";

const double LAT = 54.19;   // Koszalin
const double LON = 16.17;
const int PIN_LAMPKI = 2;   // GPIO2, stan wysoki = wlaczone
const int PO_ZACHODZIE_MIN = 15;
const int PRZED_WSCHODEM_MIN = 15;

ESP8266WebServer server(80);

// ---------- Strona WWW ----------
const char PAGE[] PROGMEM = R"HTML(
<!DOCTYPE html>
<html lang="pl"><head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>Lampki choinkowe</title>
<style>
  body{font-family:system-ui,sans-serif;background:#111;color:#eee;margin:0;padding:16px;max-width:480px;margin:auto}
  h1{font-size:1.3em;margin:0 0 12px}
  .card{background:#1e1e1e;border-radius:10px;padding:14px;margin-bottom:12px}
  .big{font-size:1.6em;font-weight:bold}
  .on{color:#4caf50}.off{color:#999}.bad{color:#f44336}
  table{width:100%;border-collapse:collapse}
  td{padding:4px 0}td:last-child{text-align:right}
  .log{font-family:monospace;font-size:.8em;color:#bbb}
  .log div{padding:2px 0;border-bottom:1px solid #2a2a2a}
</style></head><body>
<h1>Lampki choinkowe - Koszalin</h1>
<div class="card"><div>Lampki</div><div id="lampki" class="big">...</div></div>
<div class="card"><table>
<tr><td>Czas</td><td id="czas">-</td></tr>
<tr><td>Wschód słońca</td><td id="wschod">-</td></tr>
<tr><td>Zachód słońca</td><td id="zachod">-</td></tr>
<tr><td>Włączenie</td><td id="wlacz">-</td></tr>
<tr><td>Wyłączenie</td><td id="wylacz">-</td></tr>
</table></div>
<div class="card"><table>
<tr><td>WiFi</td><td id="wifi">-</td></tr>
<tr><td>Adres IP</td><td id="ip">-</td></tr>
<tr><td>Sygnał</td><td id="rssi">-</td></tr>
<tr><td>Czas z NTP</td><td id="ntp">-</td></tr>
<tr><td>Uptime</td><td id="uptime">-</td></tr>
<tr><td>Wolna pamięć</td><td id="heap">-</td></tr>
</table></div>
<div class="card"><div style="margin-bottom:6px">Ostatnie zdarzenia</div><div id="log" class="log"></div></div>
<div style="color:#666;font-size:.75em" id="odsw"></div>
<script>
function fmt(s){var d=Math.floor(s/86400),h=Math.floor(s%86400/3600),m=Math.floor(s%3600/60);
  return (d?d+"d ":"")+h+"h "+m+"m "+(s%60)+"s";}
function $(i){return document.getElementById(i);}
function odswiez(){
  fetch("/status").then(r=>r.json()).then(j=>{
    var l=$("lampki");l.textContent=j.lampki===1?"WŁĄCZONE":(j.lampki===0?"WYŁĄCZONE":"nieznany");
    l.className="big "+(j.lampki===1?"on":"off");
    $("czas").textContent=j.czas;$("wschod").textContent=j.wschod;$("zachod").textContent=j.zachod;
    $("wlacz").textContent=j.wlacz;$("wylacz").textContent=j.wylacz;
    $("wifi").textContent=j.wifi?"połączono":"brak";$("wifi").className=j.wifi?"on":"bad";
    $("ip").textContent=j.ip;$("rssi").textContent=j.rssi+" dBm";
    $("ntp").textContent=j.ntp?"OK":"oczekiwanie";$("ntp").className=j.ntp?"on":"bad";
    $("uptime").textContent=fmt(j.uptime);$("heap").textContent=(j.heap/1024).toFixed(1)+" kB";
    $("log").innerHTML=j.log.map(x=>"<div>"+x+"</div>").join("");
    $("odsw").textContent="Odświeżono: "+new Date().toLocaleTimeString();
  }).catch(()=>{$("odsw").textContent="Brak połączenia z urządzeniem";});
}
odswiez();setInterval(odswiez,5000);
</script></body></html>
)HTML";

// ---------- Obliczenia slonca (algorytm NOAA) ----------
bool sunTimesUTC(int dayOfYear, double &riseMin, double &setMin) {
  double g = 2.0 * M_PI / 365.0 * (dayOfYear - 1);
  double eqtime = 229.18 * (0.000075 + 0.001868 * cos(g) - 0.032077 * sin(g)
                  - 0.014615 * cos(2 * g) - 0.040849 * sin(2 * g));
  double decl = 0.006918 - 0.399912 * cos(g) + 0.070257 * sin(g)
                - 0.006758 * cos(2 * g) + 0.000907 * sin(2 * g)
                - 0.002697 * cos(3 * g) + 0.00148 * sin(3 * g);
  double lat = LAT * M_PI / 180.0;
  double c = (cos(90.833 * M_PI / 180.0) / (cos(lat) * cos(decl))) - tan(lat) * tan(decl);
  if (c > 1.0 || c < -1.0) return false;
  double ha = acos(c) * 180.0 / M_PI;
  riseMin = 720.0 - 4.0 * (LON + ha) - eqtime;
  setMin  = 720.0 - 4.0 * (LON - ha) - eqtime;
  return true;
}

String hm(double minutes) {
  int m = (int)round(minutes);
  m = ((m % 1440) + 1440) % 1440;
  char buf[6];
  snprintf(buf, sizeof(buf), "%02d:%02d", m / 60, m % 60);
  return String(buf);
}

// ---------- Stan ----------
bool wifiBylo = false;
bool czasOk = false;
int stanLampek = -1;            // -1 = nieznany, 0 = wylaczone, 1 = wlaczone
int ostatniDzien = -1;
unsigned long ostatniStatus = 0;
unsigned long ostatniTick = 0;

String czasS = "-", wschodS = "--:--", zachodS = "--:--", wlaczS = "--:--", wylaczS = "--:--";

// Bufor ostatnich zdarzen (pierscieniowy)
const int LOG_N = 8;
String zdarzenia[LOG_N];
int zdHead = 0, zdCount = 0;

void zdarz(const String &msg) {
  Serial.println(msg);
  String linia;
  time_t now = time(nullptr);
  if (now > 1700000000) {
    struct tm t;
    localtime_r(&now, &t);
    char buf[10];
    strftime(buf, sizeof(buf), "%H:%M:%S", &t);
    linia = String(buf) + " ";
  } else {
    linia = "up " + String(millis() / 1000) + "s ";
  }
  linia += msg;
  zdarzenia[zdHead] = linia;
  zdHead = (zdHead + 1) % LOG_N;
  if (zdCount < LOG_N) zdCount++;
}

void ustawLampki(bool on, const char* powod) {
  if (stanLampek == (int)on) return;
  stanLampek = on;
  digitalWrite(PIN_LAMPKI, on ? HIGH : LOW);
  zdarz(String(on ? "[LAMPKI] WLACZONE - " : "[LAMPKI] WYLACZONE - ") + powod);
}

// ---------- Serwer WWW ----------
void handleRoot() {
  server.send_P(200, "text/html; charset=utf-8", PAGE);
}

void handleStatus() {
  String j;
  j.reserve(900);
  j += "{\"czas\":\"" + czasS + "\"";
  j += ",\"wifi\":" + String(WiFi.status() == WL_CONNECTED ? "true" : "false");
  j += ",\"ip\":\"" + WiFi.localIP().toString() + "\"";
  j += ",\"rssi\":" + String(WiFi.RSSI());
  j += ",\"ntp\":" + String(czasOk ? "true" : "false");
  j += ",\"lampki\":" + String(stanLampek);
  j += ",\"wschod\":\"" + wschodS + "\"";
  j += ",\"zachod\":\"" + zachodS + "\"";
  j += ",\"wlacz\":\"" + wlaczS + "\"";
  j += ",\"wylacz\":\"" + wylaczS + "\"";
  j += ",\"uptime\":" + String(millis() / 1000);
  j += ",\"heap\":" + String(ESP.getFreeHeap());
  j += ",\"log\":[";
  for (int i = 0; i < zdCount; i++) {          // od najnowszego
    int idx = (zdHead - 1 - i + LOG_N) % LOG_N;
    if (i) j += ",";
    j += "\"" + zdarzenia[idx] + "\"";
  }
  j += "]}";
  server.sendHeader("Cache-Control", "no-store");
  server.send(200, "application/json", j);
}

// ---------- Setup / loop ----------
void setup() {
  Serial.begin(115200);
  delay(100);
  Serial.println();
  Serial.println("=== Sterownik lampek choinkowych (Koszalin) ===");

  pinMode(PIN_LAMPKI, OUTPUT);
  digitalWrite(PIN_LAMPKI, LOW);
  Serial.println("[START] Lampki wylaczone (GPIO2 = LOW)");

  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  Serial.print("[WIFI] Laczenie z siecia: ");
  Serial.println(WIFI_SSID);

  configTime("CET-1CEST,M3.5.0,M10.5.0/3", "pool.ntp.org", "time.google.com");
  Serial.println("[NTP] Uruchomiono synchronizacje czasu");

  server.on("/", handleRoot);
  server.on("/status", handleStatus);
  server.begin();
  Serial.println("[WWW] Serwer HTTP uruchomiony na porcie 80");
}

void loop() {
  server.handleClient();                       // obsluga przegladarki
  if (millis() - ostatniTick < 1000) return;   // logika raz na sekunde
  ostatniTick = millis();

  // --- Stan WiFi ---
  bool wifiTeraz = (WiFi.status() == WL_CONNECTED);
  if (wifiTeraz && !wifiBylo) {
    zdarz("[WIFI] Polaczono, IP: " + WiFi.localIP().toString() +
          ", sygnal: " + String(WiFi.RSSI()) + " dBm");
    Serial.println("[WWW] Strona: http://" + WiFi.localIP().toString());
  } else if (!wifiTeraz && wifiBylo) {
    zdarz("[WIFI] Utracono polaczenie, ponawiam...");
  }
  wifiBylo = wifiTeraz;

  // --- Czas i lampki ---
  time_t now = time(nullptr);
  bool czasTeraz = (now > 1700000000);

  if (czasTeraz && !czasOk) {
    struct tm t0;
    localtime_r(&now, &t0);
    char buf[32];
    strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M:%S", &t0);
    zdarz(String("[NTP] Czas zsynchronizowany: ") + buf +
          (t0.tm_isdst > 0 ? " (CEST)" : " (CET)"));
  }
  czasOk = czasTeraz;

  if (czasTeraz) {
    struct tm t;
    localtime_r(&now, &t);

    char buf[24];
    strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M:%S", &t);
    czasS = buf;

    double riseUtc, setUtc;
    if (sunTimesUTC(t.tm_yday + 1, riseUtc, setUtc)) {
      int offset = (t.tm_isdst > 0) ? 120 : 60;
      double sunrise = riseUtc + offset;
      double sunset  = setUtc + offset;
      double nowMin  = t.tm_hour * 60 + t.tm_min + t.tm_sec / 60.0;

      double onAt  = sunset + PO_ZACHODZIE_MIN;
      double offAt = sunrise - PRZED_WSCHODEM_MIN;

      wschodS = hm(sunrise);
      zachodS = hm(sunset);
      wlaczS  = hm(onAt);
      wylaczS = hm(offAt);

      if (t.tm_yday != ostatniDzien) {
        ostatniDzien = t.tm_yday;
        Serial.println("[SLONCE] Wschod: " + wschodS + ", zachod: " + zachodS);
        Serial.println("[PLAN] Wlaczenie: " + wlaczS + ", wylaczenie: " + wylaczS);
      }

      bool on = (nowMin >= onAt) || (nowMin < offAt);
      ustawLampki(on, on ? "po zachodzie slonca" : "przed wschodem slonca");

      if (millis() - ostatniStatus >= 60000UL || ostatniStatus == 0) {
        ostatniStatus = millis();
        strftime(buf, sizeof(buf), "%H:%M:%S", &t);
        Serial.print("[STATUS] ");
        Serial.print(buf);
        Serial.print(" | WiFi: ");
        Serial.print(wifiTeraz ? "OK" : "BRAK");
        Serial.print(" | lampki: ");
        Serial.print(stanLampek ? "ON" : "OFF");
        Serial.print(" | heap: ");
        Serial.println(ESP.getFreeHeap());
      }
    }
  } else if (millis() - ostatniStatus >= 5000UL || ostatniStatus == 0) {
    ostatniStatus = millis();
    Serial.println("[NTP] Oczekiwanie na synchronizacje czasu...");
  }
}
