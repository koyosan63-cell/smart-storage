
#define ENABLE_TELEGRAM 0

#include <WiFi.h>
#include <WebServer.h>
#include <Preferences.h>
#include <DHT.h>
#include <WiFiManager.h>
#include <HTTPClient.h>

#if ENABLE_TELEGRAM
#include <WiFiClientSecure.h>
const char* BOT_TOKEN = "PUT_BOT_TOKEN_HERE";
const char* CHAT_ID   = "PUT_CHAT_ID_HERE";
#endif

// ====== إعدادات الشبكة (تُدخل من الهاتف عبر WiFiManager) ======
const char* AP_NAME = "Storage-Monitor";
const char* AP_PASS = "12345678";

// ====== ThingSpeak ======
const char* THINGSPEAK_API_KEY = "ضع_Write_API_Key_هنا";
const unsigned long THINGSPEAK_INTERVAL_MS = 20000;  // الحد الأدنى للحساب المجاني 15 ثانية
unsigned long lastThingSpeak = 0;

// ====== التحكم عن بعد (قناة ThingSpeak ثانية للأوامر، يجب أن تكون Private) ======
const char* CONTROL_CHANNEL_ID = "3618208";
const char* CONTROL_READ_KEY   = "RKH53B1WWAGP4RXH";
const char* CONTROL_PIN        = "20272027";  
unsigned long lastCtrlId = 0;

// ====== الأطراف ======
#define DHTPIN 4
#define DHTTYPE DHT11
const int RELAY1_PIN = 26;   // تبريد
const int RELAY2_PIN = 27;   // إنذار
const bool ACTIVE_LOW = true;

// ====== إعدادات عامة ======
const unsigned long READ_INTERVAL_MS   = 2000;   // DHT11 لا يقرأ أسرع من ثانيتين
const unsigned long ALARM_DELAY_MS     = 10000;  // مدة الخروج عن المجال قبل الإنذار (10 ثوانٍ للتجربة، اجعلها 60000 في الاستخدام الفعلي)
const unsigned long HISTORY_INTERVAL_MS = 30000; // تسجيل نقطة في الرسم كل 30 ثانية
const float COOL_HYSTERESIS = 1.0;               // هامش إيقاف التبريد

DHT dht(DHTPIN, DHTTYPE);
WebServer server(80);
Preferences prefs;

// ====== الحدود الآمنة (تُحفظ في الذاكرة الدائمة) ======
struct Limits {
  float tmin, tmax, hmin, hmax;
} limits;

// ====== حالات النظام ======
enum Status { ST_OK = 0, ST_TEMP_HIGH, ST_TEMP_LOW, ST_HUM_HIGH, ST_HUM_LOW, ST_SENSOR };
const char* STATUS_TXT[] = {
  "الحالة طبيعية", "الحرارة مرتفعة", "الحرارة منخفضة",
  "الرطوبة مرتفعة", "الرطوبة منخفضة", "عطل في الحساس"
};

float temperature = 0, humidity = 0;
bool sensorOk = false;
int failCount = 0;
int currentStatus = ST_OK;

bool coolingOn = false;
bool alarmActive = false;
bool muted = false;
int lastAlarmStatus = ST_OK;
unsigned long badSince = 0;

unsigned long lastRead = 0, lastSample = 0;
bool wasConnected = false;

// ====== سجل القراءات (للرسم البياني) ======
const int HIST = 120;   // 120 نقطة × 30 ثانية = ساعة واحدة
float histT[HIST], histH[HIST];
int histCount = 0, histHead = 0;

// ====== سجل الأحداث ======
struct EventLog { unsigned long t; uint8_t code; float val; };
const int EVMAX = 10;
EventLog events[EVMAX];
int evCount = 0, evHead = 0;

// ====== صفحة الويب ======
const char PAGE[] PROGMEM = R"rawliteral(
<!DOCTYPE html><html lang="ar" dir="rtl"><head><meta charset="UTF-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>مراقبة التخزين الذكية</title>
<style>
:root{--bg:#f4f6f8;--card:#fff;--tx:#111827;--mut:#6b7280;--ok:#16a34a;--bad:#dc2626;--line:#e5e7eb}
@media (prefers-color-scheme:dark){:root{--bg:#0f172a;--card:#1e293b;--tx:#f1f5f9;--mut:#94a3b8;--line:#334155}}
*{box-sizing:border-box}
body{margin:0;font-family:Tahoma,Arial,sans-serif;background:var(--bg);color:var(--tx);padding:16px}
.wrap{max-width:720px;margin:0 auto}
h1{font-size:20px;margin:4px 0 14px}
.banner{padding:14px;border-radius:12px;color:#fff;font-weight:bold;text-align:center;font-size:17px;margin-bottom:14px;background:#6b7280}
.banner.ok{background:var(--ok)}.banner.bad{background:var(--bad);animation:pulse 1s infinite}
@keyframes pulse{50%{opacity:.75}}
.card{background:var(--card);border-radius:12px;padding:14px;margin-bottom:14px;border:1px solid var(--line)}
.grid{display:grid;grid-template-columns:1fr 1fr;gap:12px}
.big{font-size:40px;font-weight:bold;text-align:center}
.lbl{color:var(--mut);text-align:center;font-size:13px}
.row{display:flex;justify-content:space-between;padding:6px 0;border-bottom:1px solid var(--line)}
.row:last-child{border:0}
canvas{width:100%;height:220px;display:block}
label{display:block;font-size:13px;color:var(--mut);margin-bottom:4px}
input{width:100%;padding:8px;border-radius:8px;border:1px solid var(--line);background:var(--bg);color:var(--tx);font-size:16px}
button{padding:10px 16px;border:0;border-radius:10px;background:#2563eb;color:#fff;font-size:15px;cursor:pointer;margin:4px 2px}
button.alt{background:#64748b}
button.mute{background:var(--bad);display:none}
ul{list-style:none;margin:0;padding:0}
li{padding:7px 0;border-bottom:1px solid var(--line);font-size:14px}
li:last-child{border:0}
.small{font-size:12px;color:var(--mut);text-align:center;margin-top:6px}
</style></head><body><div class="wrap">
<h1>🌡️ نظام مراقبة التخزين الذكي</h1>
<div id="banner" class="banner">جارٍ الاتصال...</div>
<button id="mute" class="mute" onclick="toggleMute()">كتم الإنذار</button>

<div class="card"><div class="grid">
  <div><div class="big"><span id="t">--</span>°</div><div class="lbl">الحرارة (°م)</div></div>
  <div><div class="big"><span id="h">--</span>%</div><div class="lbl">الرطوبة</div></div>
</div></div>

<div class="card">
  <div class="row"><span>التبريد (القناة 1)</span><b id="r1">--</b></div>
  <div class="row"><span>جهاز الإنذار (القناة 2)</span><b id="r2">--</b></div>
  <div class="row"><span>المجال الآمن</span><b id="range">--</b></div>
  <div class="row"><span>مدة التشغيل</span><b id="up">--</b></div>
</div>

<div class="card"><b>الرسم البياني</b>
  <canvas id="chart"></canvas>
  <div class="small"><span style="color:#dc2626">■ الحرارة (يسار)</span> &nbsp; <span style="color:#2563eb">■ الرطوبة (يمين)</span> &nbsp; <span id="span"></span></div>
</div>

<div class="card"><b>الحدود الآمنة</b>
  <div style="margin:8px 0">
    <button class="alt" onclick="preset(2,25,30,60)">أدوية</button>
    <button class="alt" onclick="preset(2,8,30,70)">أدوية مبرّدة</button>
    <button class="alt" onclick="preset(1,5,40,85)">ثلاجة طعام</button>
    <button class="alt" onclick="preset(10,25,30,60)">مخزن جاف</button>
  </div>
  <div class="grid">
    <div><label>أدنى حرارة</label><input id="tmin" type="number" step="0.5"></div>
    <div><label>أعلى حرارة</label><input id="tmax" type="number" step="0.5"></div>
    <div><label>أدنى رطوبة</label><input id="hmin" type="number" step="1"></div>
    <div><label>أعلى رطوبة</label><input id="hmax" type="number" step="1"></div>
  </div>
  <button onclick="save()">حفظ</button> <span id="msg"></span>
</div>

<div class="card"><b>سجل الأحداث</b><ul id="ev"><li>لا توجد أحداث</li></ul></div>
<div class="small">DHT11: دقة الحرارة ±2° والرطوبة ±5%</div>
</div>
<script>
const ST=['الحالة طبيعية','الحرارة مرتفعة','الحرارة منخفضة','الرطوبة مرتفعة','الرطوبة منخفضة','عطل في الحساس'];
const $=id=>document.getElementById(id);
let inited=false,muted=false;

function age(s){if(s<60)return s+' ث';if(s<3600)return Math.floor(s/60)+' د';return Math.floor(s/3600)+' س '+Math.floor(s%3600/60)+' د';}

async function loadData(){
  try{
    const d=await (await fetch('/data')).json();
    $('t').textContent=d.sensor?d.t.toFixed(1):'--';
    $('h').textContent=d.sensor?d.h.toFixed(0):'--';
    const b=$('banner');
    b.className='banner '+(d.st==0?'ok':'bad');
    b.textContent=(d.st==0?'✅ ':'⚠️ ')+ST[d.st]+(d.st!=0?(d.alarm?' — الإنذار فعّال':' — قيد التحقق'):'');
    $('r1').textContent=d.r1?'يعمل':'متوقف';
    $('r2').textContent=d.r2?'يعمل':'متوقف';
    $('range').textContent=d.tmin+' – '+d.tmax+' °م | '+d.hmin+' – '+d.hmax+' %';
    $('up').textContent=age(d.up);
    muted=d.muted;
    $('mute').style.display=d.alarm?'inline-block':'none';
    $('mute').textContent=muted?'إعادة تفعيل الإنذار':'كتم الإنذار';
    if(!inited){$('tmin').value=d.tmin;$('tmax').value=d.tmax;$('hmin').value=d.hmin;$('hmax').value=d.hmax;inited=true;}
    const ul=$('ev');
    if(d.ev.length){
      ul.innerHTML=d.ev.map(e=>{
        let txt=e.c==0?'عادت القراءات إلى المجال الآمن':ST[e.c]+' ('+e.v.toFixed(1)+((e.c==1||e.c==2)?' °م':' %')+')';
        return '<li>'+(e.c==0?'✅ ':'⚠️ ')+txt+' <span style="color:var(--mut)">— منذ '+age(e.a)+'</span></li>';
      }).join('');
    }
  }catch(e){
    $('banner').className='banner bad';
    $('banner').textContent='انقطع الاتصال بالجهاز';
  }
}

async function loadHist(){
  try{
    const d=await (await fetch('/history')).json();
    drawChart(d.t,d.h);
    $('span').textContent='— آخر '+Math.round(d.t.length*30/60)+' دقيقة';
  }catch(e){}
}

function drawChart(T,H){
  const c=$('chart'),dpr=window.devicePixelRatio||1;
  const w=c.clientWidth,h=c.clientHeight;
  c.width=w*dpr;c.height=h*dpr;
  const x=c.getContext('2d');x.scale(dpr,dpr);
  x.clearRect(0,0,w,h);
  const col=getComputedStyle(document.body).color;
  const pad=30,top=10,pw=w-pad*2,ph=h-top-20;
  x.font='11px sans-serif';x.direction='ltr';x.textAlign='left';
  for(let i=0;i<=4;i++){
    const y=top+ph*i/4;
    x.strokeStyle='rgba(128,128,128,.25)';x.lineWidth=1;
    x.beginPath();x.moveTo(pad,y);x.lineTo(w-pad,y);x.stroke();
    x.fillStyle='#dc2626';x.fillText(String(50-i*12.5),2,y+4);
    x.fillStyle='#2563eb';x.fillText(String(100-i*25),w-pad+4,y+4);
  }
  if(T.length<2){x.fillStyle=col;x.fillText('جارٍ جمع البيانات...',w/2-40,h/2);return;}
  function line(a,max,color){
    x.strokeStyle=color;x.lineWidth=2;x.beginPath();
    a.forEach((v,i)=>{
      const px=pad+pw*i/(a.length-1),py=top+ph*(1-Math.min(Math.max(v,0),max)/max);
      if(i)x.lineTo(px,py);else x.moveTo(px,py);
    });
    x.stroke();
  }
  line(T,50,'#dc2626');line(H,100,'#2563eb');
}

function preset(a,b,c,d){$('tmin').value=a;$('tmax').value=b;$('hmin').value=c;$('hmax').value=d;}

async function save(){
  const q='tmin='+$('tmin').value+'&tmax='+$('tmax').value+'&hmin='+$('hmin').value+'&hmax='+$('hmax').value;
  try{
    const r=await fetch('/set?'+q);
    $('msg').textContent=r.ok?'تم الحفظ ✓':'قيم غير صحيحة (الأدنى يجب أن يكون أقل من الأعلى)';
  }catch(e){$('msg').textContent='فشل الاتصال';}
  loadData();
}

async function toggleMute(){await fetch('/mute?on='+(muted?0:1));loadData();}

loadData();loadHist();
setInterval(loadData,3000);
setInterval(loadHist,30000);
window.addEventListener('resize',loadHist);
</script></body></html>
)rawliteral";

// ====== الريليه ======
void applyRelay(int pin, bool state) {
  if (ACTIVE_LOW) digitalWrite(pin, state ? LOW : HIGH);
  else            digitalWrite(pin, state ? HIGH : LOW);
}

// ====== الإعدادات المحفوظة ======
void loadLimits() {
  prefs.begin("storage", true);
  limits.tmin = prefs.getFloat("tmin", 2.0);
  limits.tmax = prefs.getFloat("tmax", 25.0);
  limits.hmin = prefs.getFloat("hmin", 30.0);
  limits.hmax = prefs.getFloat("hmax", 60.0);
  prefs.end();
}

void saveLimits() {
  prefs.begin("storage", false);
  prefs.putFloat("tmin", limits.tmin);
  prefs.putFloat("tmax", limits.tmax);
  prefs.putFloat("hmin", limits.hmin);
  prefs.putFloat("hmax", limits.hmax);
  prefs.end();
}

// ====== تيليجرام (اختياري) ======
#if ENABLE_TELEGRAM
String urlEncode(const String& s) {
  String out;
  const char* hex = "0123456789ABCDEF";
  for (size_t i = 0; i < s.length(); i++) {
    unsigned char c = (unsigned char)s[i];
    if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
      out += (char)c;
    } else {
      out += '%';
      out += hex[c >> 4];
      out += hex[c & 15];
    }
  }
  return out;
}

void sendTelegram(const String& msg) {
  if (WiFi.status() != WL_CONNECTED) return;
  WiFiClientSecure client;
  client.setInsecure();
  HTTPClient http;
  String url = "https://api.telegram.org/bot" + String(BOT_TOKEN) +
               "/sendMessage?chat_id=" + String(CHAT_ID) + "&text=" + urlEncode(msg);
  if (http.begin(client, url)) {
    http.GET();
    http.end();
  }
}
#else
void sendTelegram(const String&) {}
#endif

// ====== المنطق ======
void pushHistory(float t, float h) {
  histT[histHead] = t;
  histH[histHead] = h;
  histHead = (histHead + 1) % HIST;
  if (histCount < HIST) histCount++;
}

void raiseEvent(int st) {
  float v = (st == ST_TEMP_HIGH || st == ST_TEMP_LOW) ? temperature : humidity;
  events[evHead] = { millis(), (uint8_t)st, v };
  evHead = (evHead + 1) % EVMAX;
  if (evCount < EVMAX) evCount++;

  String msg = String(st == ST_OK ? "✅ " : "⚠️ ") + STATUS_TXT[st];
  if (sensorOk) {
    msg += " | الحرارة: " + String(temperature, 1) + " | الرطوبة: " + String(humidity, 0) + "%";
  }
  Serial.println(msg);
  sendTelegram(msg);
}

int evaluate() {
  if (!sensorOk) return ST_SENSOR;
  if (temperature > limits.tmax) return ST_TEMP_HIGH;
  if (temperature < limits.tmin) return ST_TEMP_LOW;
  if (humidity > limits.hmax)    return ST_HUM_HIGH;
  if (humidity < limits.hmin)    return ST_HUM_LOW;
  return ST_OK;
}

void updateAlarm(int st) {
  unsigned long now = millis();
  if (st != ST_OK) {
    if (badSince == 0) badSince = now;
    if (!alarmActive && now - badSince >= ALARM_DELAY_MS) {
      alarmActive = true;
      lastAlarmStatus = st;
      raiseEvent(st);
    } else if (alarmActive && st != lastAlarmStatus) {
      lastAlarmStatus = st;
      raiseEvent(st);
    }
  } else {
    badSince = 0;
    if (alarmActive) {
      alarmActive = false;
      muted = false;
      lastAlarmStatus = ST_OK;
      raiseEvent(ST_OK);
    }
  }
}

void updateOutputs() {
  if (!sensorOk) coolingOn = false;
  else if (temperature > limits.tmax) coolingOn = true;
  else if (temperature < limits.tmax - COOL_HYSTERESIS) coolingOn = false;

  applyRelay(RELAY1_PIN, coolingOn);
  applyRelay(RELAY2_PIN, alarmActive && !muted);
}

void readSensor() {
  float t = dht.readTemperature();
  float h = dht.readHumidity();

  if (isnan(t) || isnan(h)) {
    if (failCount < 100) failCount++;
    if (failCount >= 3) sensorOk = false;
    Serial.println("فشل قراءة الحساس!");
    return;
  }

  failCount = 0;
  sensorOk = true;
  temperature = t;
  humidity = h;

  Serial.print("الحرارة: ");
  Serial.print(temperature, 1);
  Serial.print(" C | الرطوبة: ");
  Serial.print(humidity, 0);
  Serial.println(" %");
}

// ====== معالجات الويب ======
void handleRoot() {
  server.send_P(200, "text/html; charset=utf-8", PAGE);
}

void handleData() {
  unsigned long now = millis();
  String j = "{";
  j += "\"sensor\":" + String(sensorOk ? "true" : "false");
  j += ",\"t\":" + String(sensorOk ? temperature : 0, 1);
  j += ",\"h\":" + String(sensorOk ? humidity : 0, 1);
  j += ",\"st\":" + String(currentStatus);
  j += ",\"alarm\":" + String(alarmActive ? "true" : "false");
  j += ",\"muted\":" + String(muted ? "true" : "false");
  j += ",\"r1\":" + String(coolingOn ? "true" : "false");
  j += ",\"r2\":" + String((alarmActive && !muted) ? "true" : "false");
  j += ",\"tmin\":" + String(limits.tmin, 1);
  j += ",\"tmax\":" + String(limits.tmax, 1);
  j += ",\"hmin\":" + String(limits.hmin, 0);
  j += ",\"hmax\":" + String(limits.hmax, 0);
  j += ",\"up\":" + String(now / 1000);
  j += ",\"ev\":[";
  for (int i = 0; i < evCount; i++) {
    int idx = (evHead - 1 - i + EVMAX) % EVMAX;   // الأحدث أولاً
    if (i) j += ",";
    j += "{\"a\":" + String((now - events[idx].t) / 1000);
    j += ",\"c\":" + String(events[idx].code);
    j += ",\"v\":" + String(events[idx].val, 1) + "}";
  }
  j += "]}";
  server.send(200, "application/json; charset=utf-8", j);
}

void handleHistory() {
  int start = (histHead - histCount + HIST) % HIST;
  String j = "{\"t\":[";
  for (int i = 0; i < histCount; i++) {
    if (i) j += ",";
    j += String(histT[(start + i) % HIST], 1);
  }
  j += "],\"h\":[";
  for (int i = 0; i < histCount; i++) {
    if (i) j += ",";
    j += String(histH[(start + i) % HIST], 0);
  }
  j += "]}";
  server.send(200, "application/json; charset=utf-8", j);
}

void handleSet() {
  if (!(server.hasArg("tmin") && server.hasArg("tmax") &&
        server.hasArg("hmin") && server.hasArg("hmax"))) {
    server.send(400, "text/plain", "missing");
    return;
  }
  float a = server.arg("tmin").toFloat();
  float b = server.arg("tmax").toFloat();
  float c = server.arg("hmin").toFloat();
  float d = server.arg("hmax").toFloat();

  if (a >= b || c >= d || a < -40 || b > 80 || c < 0 || d > 100) {
    server.send(400, "text/plain", "invalid");
    return;
  }
  limits = { a, b, c, d };
  saveLimits();
  Serial.println("تم تحديث الحدود الآمنة.");
  server.send(200, "text/plain", "ok");
}

void handleMute() {
  muted = server.arg("on") == "1";
  updateOutputs();
  server.send(200, "text/plain", "ok");
}

// ====== الواي فاي ======
bool connectWiFi() {
  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false);
  WiFi.setAutoReconnect(true);

  WiFiManager wm;

  // نافذة 4 ثوانٍ: اضغط BOOT لمسح الشبكة المحفوظة
  pinMode(0, INPUT_PULLUP);
  Serial.println("اضغط زر BOOT الآن (4 ثوانٍ) إذا أردت مسح الشبكة المحفوظة...");
  unsigned long t0 = millis();
  while (millis() - t0 < 4000) {
    if (digitalRead(0) == LOW) {
      wm.resetSettings();
      Serial.println("تم مسح الشبكة المحفوظة.");
      delay(1000);
      break;
    }
    delay(50);
  }

  wm.setConnectTimeout(20);
  wm.setConfigPortalTimeout(180);   // ينتظر 3 دقائق ثم يكمل بدون شبكة

  Serial.println("جاري الاتصال بالشبكة المحفوظة...");
  Serial.print("إن لم توجد، اتصل بالشبكة: ");
  Serial.print(AP_NAME);
  Serial.print("  كلمتها: ");
  Serial.println(AP_PASS);

  bool ok = wm.autoConnect(AP_NAME, AP_PASS);

  if (ok) {
    Serial.print("متصل بـ: ");
    Serial.println(WiFi.SSID());
    Serial.print("عنوان IP: ");
    Serial.println(WiFi.localIP());
  } else {
    Serial.println("لم يتم الاتصال، سيستمر النظام بالمراقبة بدون شبكة.");
  }
  return ok;
}

// ====== إرسال القراءات إلى ThingSpeak ======
void sendThingSpeak() {
  if (WiFi.status() != WL_CONNECTED || !sensorOk) return;

  String url = "http://api.thingspeak.com/update?api_key=" + String(THINGSPEAK_API_KEY) +
               "&field1=" + String(temperature, 1) +
               "&field2=" + String(humidity, 0) +
               "&field3=" + String(alarmActive ? 1 : 0);
  // حالة النظام تُرسل كنص في حقل status ليعرضها الموقع: الحدود، الريليهات، رمز الحالة، مدة التشغيل
  url += "&status=" + String(limits.tmin, 1) + "," + String(limits.tmax, 1) + "," +
         String(limits.hmin, 0) + "," + String(limits.hmax, 0) + "," +
         String(coolingOn ? 1 : 0) + "," + String((alarmActive && !muted) ? 1 : 0) + "," +
         String(currentStatus) + "," + String(millis() / 1000);

  HTTPClient http;
  http.setConnectTimeout(3000);
  http.setTimeout(3000);
  if (http.begin(url)) {
    int code = http.GET();
    if (code == 200) {
      String body = http.getString();   // رقم السجل، و 0 تعني فشل الإرسال
      Serial.print("ThingSpeak: رقم السجل = ");
      Serial.println(body);
    } else {
      Serial.print("ThingSpeak: فشل الإرسال، الرمز ");
      Serial.println(code);
    }
    http.end();
  }
}

// ====== أوامر التحكم عن بعد ======
// قيمة حقل من نص JSON بسيط (ترجع "" إذا كانت null أو غير موجودة)
String jsonValue(const String& body, const char* key) {
  String k = String("\"") + key + "\":";
  int i = body.indexOf(k);
  if (i < 0) return "";
  i += k.length();
  if (body[i] == '"') {
    int j = body.indexOf('"', i + 1);
    return j < 0 ? "" : body.substring(i + 1, j);
  }
  int j = i;
  while (j < (int)body.length() && body[j] != ',' && body[j] != '}') j++;
  String v = body.substring(i, j);
  v.trim();
  return v == "null" ? "" : v;
}

// قراءة آخر أمر من قناة التحكم وتنفيذه
// field1..4 = الحدود (أدنى حرارة، أعلى حرارة، أدنى رطوبة، أعلى رطوبة)
// field5 = كتم الإنذار (1) أو إعادة تفعيله (0) ، field6 = رمز PIN
void checkRemoteCommands() {
  if (WiFi.status() != WL_CONNECTED) return;

  String url = "http://api.thingspeak.com/channels/" + String(CONTROL_CHANNEL_ID) +
               "/feeds/last.json?api_key=" + String(CONTROL_READ_KEY);
  HTTPClient http;
  http.setConnectTimeout(3000);
  http.setTimeout(3000);
  if (!http.begin(url)) return;
  int code = http.GET();
  String body = (code == 200) ? http.getString() : "";
  http.end();
  if (body.length() == 0) return;

  unsigned long id = (unsigned long)jsonValue(body, "entry_id").toInt();
  if (id == 0 || id <= lastCtrlId) return;     // لا يوجد أمر جديد

  lastCtrlId = id;
  prefs.begin("storage", false);
  prefs.putULong("ctrlid", lastCtrlId);
  prefs.end();

  if (jsonValue(body, "field6") != String(CONTROL_PIN)) {
    Serial.println("أمر عن بعد مرفوض: رمز PIN غير صحيح");
    return;
  }

  String f1 = jsonValue(body, "field1"), f2 = jsonValue(body, "field2");
  String f3 = jsonValue(body, "field3"), f4 = jsonValue(body, "field4");
  String f5 = jsonValue(body, "field5");

  if (f1.length() && f2.length() && f3.length() && f4.length()) {
    float a = f1.toFloat(), b = f2.toFloat(), c = f3.toFloat(), d = f4.toFloat();
    if (a < b && c < d && a >= -40 && b <= 80 && c >= 0 && d <= 100) {
      limits = { a, b, c, d };
      saveLimits();
      Serial.println("تم تحديث الحدود الآمنة عن بعد.");
    } else {
      Serial.println("أمر عن بعد مرفوض: حدود غير صالحة");
    }
  }

  if (f5.length()) {
    if (f5 == "1") {
      if (alarmActive) { muted = true; Serial.println("تم كتم الإنذار عن بعد."); }
    } else {
      muted = false;
      Serial.println("تمت إعادة تفعيل الإنذار عن بعد.");
    }
    updateOutputs();
  }
}

// ====== setup / loop ======
void setup() {
  Serial.begin(115200);
  delay(500);

  pinMode(RELAY1_PIN, OUTPUT);
  pinMode(RELAY2_PIN, OUTPUT);
  applyRelay(RELAY1_PIN, false);
  applyRelay(RELAY2_PIN, false);

  loadLimits();
  prefs.begin("storage", true);
  lastCtrlId = prefs.getULong("ctrlid", 0);
  prefs.end();
  dht.begin();

  connectWiFi();

  server.on("/", handleRoot);
  server.on("/data", handleData);
  server.on("/history", handleHistory);
  server.on("/set", handleSet);
  server.on("/mute", handleMute);
  server.begin();
  Serial.println("تم تشغيل السيرفر.");
}

void loop() {
  server.handleClient();

  unsigned long now = millis();
  if (now - lastRead >= READ_INTERVAL_MS) {
    lastRead = now;
    readSensor();
    currentStatus = evaluate();
    updateAlarm(currentStatus);
    updateOutputs();

    if (sensorOk && (lastSample == 0 || now - lastSample >= HISTORY_INTERVAL_MS)) {
      lastSample = now;
      if (lastSample == 0) lastSample = 1;
      pushHistory(temperature, humidity);
    }
  }

  // إعادة الاتصال تلقائياً إذا انقطعت الشبكة (بدون إيقاف المراقبة)
  static unsigned long lastRetry = 0;
  if (WiFi.status() != WL_CONNECTED && now - lastRetry > 20000) {
    lastRetry = now;
    Serial.println("الشبكة مفقودة، إعادة المحاولة...");
    WiFi.reconnect();
  }

  // إرسال القراءات إلى ThingSpeak
  if (now - lastThingSpeak >= THINGSPEAK_INTERVAL_MS) {
    lastThingSpeak = now;
    sendThingSpeak();
    checkRemoteCommands();
  }

  // طباعة العنوان عند (إعادة) الاتصال
  bool connected = (WiFi.status() == WL_CONNECTED);
  if (connected && !wasConnected) {
    Serial.print("متصل بالشبكة. افتح: http://");
    Serial.println(WiFi.localIP());
  }
  wasConnected = connected;
}
