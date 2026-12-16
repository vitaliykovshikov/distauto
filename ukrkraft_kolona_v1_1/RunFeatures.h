#pragma once
#include <vector>
#include <algorithm>
#include <stdint.h>
#ifndef DISTAUTO_SIMULATOR
#include <LittleFS.h>
#endif

float argF(const char* name);
// Декремент у цій версії завжди ввімкнений.
struct StartStopSettings { float close, open, rate, decrement; };
StartStopSettings startStop={78.5f,78.2f,2000,10};
// Єдиний етап; назва збережена для сумісності CSV з повною версією.
const char* RUN_PHASE="BODY";
const unsigned long HISTORY_LIMIT=2UL*1024UL*1024UL;
const int TRACE_MAX=600;
struct TracePoint { uint32_t seconds; float temp, rate, ml; bool valve; };
struct RunRecord {
  bool exists=false,active=false,truncated=false;
  unsigned long id=0,start=0,duration=0,lastSample=0,traceInterval=5000,lastTrace=0;
  String date,label,result,config;
  float ml=0;
  TracePoint points[TRACE_MAX]; int count=0;
} run;
bool historyReady=false,historyWriting=false;
String historyBuffer,historyPath;
unsigned long historyFlushedAt=0;

String num(float value,int precision=2){
  if(!isfinite(value))return "null";
  char buffer[48];snprintf(buffer,sizeof(buffer),"%.*f",precision,value);return buffer;
}
String quote(const String& value){
  String out="\"";const char* text=value.c_str();
  for(size_t i=0;i<value.length();i++){
    unsigned char c=text[i];
    if(c=='"'||c=='\\'){out+='\\';out+=(char)c;}
    else if(c<32){char escaped[7];snprintf(escaped,sizeof(escaped),"\\u%04x",c);out+=escaped;}
    else out+=(char)c;
  }
  out+='"';return out;
}
bool simulatorBuild(){
#ifdef DISTAUTO_SIMULATOR
  return true;
#else
  return false;
#endif
}
float maximumRate(){return flowMlS*3600.0f;}
float controlMaximumRate(){return fminf(4000.0f,maximumRate());}
bool validRate(float rate,bool allowZero=false){
  return isfinite(flowMlS)&&flowMlS>0&&isfinite(rate)&&
    ((allowZero&&rate==0)||rate>=flowMlS*.2f)&&rate<=controlMaximumRate();
}
bool readyToStart(){
  if(mode!=M_IDLE){server.send(409,"text/plain; charset=utf-8","Спочатку зупиніть поточний процес");return false;}
  if(!isfinite(temperature)||millis()-lastGoodRead>=SENSOR_FAIL_MS||!isfinite(tAlarm)||temperature>=tAlarm){
    server.send(400,"text/plain; charset=utf-8","Перевірте датчик та аварійну температуру");return false;
  }
  return true;
}
// reduce залишено у JSON, щоб звіт коректно відкривався у повній версії.
String startStopJson(){
  return String("{\"close\":")+num(startStop.close)+",\"open\":"+num(startStop.open)+",\"rate\":"+num(startStop.rate)+",\"decrement\":"+num(startStop.decrement)+",\"reduce\":true}";
}
String configJson(){
  return String("{\"flowMlS\":")+num(flowMlS,4)+",\"alarm\":"+num(tAlarm)+",\"startStop\":"+startStopJson()+"}";
}
float liveRunMl(){return run.ml+(run.active&&valveIsOpen?(millis()-openedAt)/1000.0f*flowMlS:0);}
void accountRun(float ml){if(run.active)run.ml+=ml;}
float currentRate(){return manualStop||coolingBlock||!run.active?0:baseRate*rateFactor;}
String runMeta(){
  return String("{\"schema\":1,\"id\":")+String(run.id)+",\"startedAt\":"+quote(run.date)+",\"label\":"+quote(run.label)+",\"kind\":\"startstop\",\"parameters\":"+run.config+"}";
}
unsigned long historyBudget(){
#ifdef DISTAUTO_SIMULATOR
  return 0;
#else
  unsigned long total=historyReady?LittleFS.totalBytes():0;
  return total>32768UL?std::min(HISTORY_LIMIT,total-32768UL):0;
#endif
}
void flushHistory(){
#ifndef DISTAUTO_SIMULATOR
  if(!historyWriting||!historyBuffer.length())return;
  if(LittleFS.usedBytes()+historyBuffer.length()>historyBudget()){
    run.truncated=true;historyWriting=false;historyBuffer="";return;
  }
  File file=LittleFS.open(historyPath.c_str(),"a");
  if(!file || file.print(historyBuffer)!=historyBuffer.length()){run.truncated=true;historyWriting=false;}
  file.close();historyBuffer="";
  historyFlushedAt=millis();
#endif
}
void queueHistory(const String& line){
  if(!historyWriting)return;
  historyBuffer+=line;
  if(historyBuffer.length()>=1024)flushHistory();
}
void recordRunSample(unsigned long now,bool force=false){
  if(!run.active)return;
  if(!force && now-run.lastSample<5000UL)return;
  run.lastSample=now;
  unsigned long seconds=(now-run.start)/1000UL;
  TracePoint p={(uint32_t)seconds,temperature,currentRate(),liveRunMl(),valveIsOpen};
  if(force || !run.count || now-run.lastTrace>=run.traceInterval){
    if(run.count>=TRACE_MAX){
      int kept=0;for(int i=0;i<run.count;i+=2)run.points[kept++]=run.points[i];
      run.count=kept;run.traceInterval*=2;
    }
    run.points[run.count++]=p;run.lastTrace=now;
  }
  queueHistory(String(seconds)+","+num(p.temp)+","+RUN_PHASE+","+num(p.rate)+","+(p.valve?"1":"0")+","+num(p.ml)+"\n");
  if(now-historyFlushedAt>=30000UL)flushHistory();
}
void logStateChange(){recordRunSample(millis(),true);}
void beginRun(){
  run.exists=true;run.active=true;run.truncated=false;run.duration=0;run.lastSample=0;
  run.traceInterval=5000;run.lastTrace=0;run.count=0;run.ml=0;run.result="";
  run.start=millis();
  run.id=prefs.getULong("runId",0)+1;prefs.putULong("runId",run.id);
  run.label=server.arg("label");if(!run.label.length()||run.label.length()>96)run.label="Старт-стоп";
  run.date=server.arg("date");if(run.date.length()>32)run.date="";
  run.config=configJson();historyWriting=false;historyBuffer="";
#ifndef DISTAUTO_SIMULATOR
  if(historyReady){
    historyPath=String("/history/run-")+String(run.id)+".csv";
    while(LittleFS.exists(historyPath.c_str())){run.id++;historyPath=String("/history/run-")+String(run.id)+".csv";}
    prefs.putULong("runId",run.id);
    File file=LittleFS.open(historyPath.c_str(),"w");
    historyWriting=(bool)file;file.close();
    if(historyWriting){queueHistory(String("# distauto-run-v1\n#meta,")+runMeta()+"\nelapsed_s,temperature_c,phase,rate_ml_h,valve,delivered_ml\n");flushHistory();}
    else run.truncated=true;
  }else run.truncated=true;
#endif
}
String runSummary(){
  String out=String("{\"durationSeconds\":")+String((run.active?millis()-run.start:run.duration)/1000UL)+
    ",\"deliveredMl\":"+num(liveRunMl())+",\"result\":"+quote(run.result)+",\"active\":"+b(run.active)+
    ",\"historyIncomplete\":"+b(run.truncated)+"}";
  return out;
}
void endRun(const char* result){
  if(!run.active)return;
  recordRunSample(millis(),true);run.duration=millis()-run.start;run.result=result;run.active=false;
  queueHistory(String("#summary,")+runSummary()+"\n");flushHistory();historyWriting=false;
}
// Keep the complete response out of the device heap, including for a full graph.
class ReportStream {
  char buffer[768];size_t used=0;
public:
  void flush(){if(used){server.sendContent(buffer,used);used=0;}}
  void add(const char* p,size_t remaining){
    while(remaining){
      size_t n=std::min(remaining,sizeof(buffer)-used);
      memcpy(buffer+used,p,n);used+=n;p+=n;remaining-=n;
      if(used==sizeof(buffer))flush();
    }
  }
  void add(const String& text){add(text.c_str(),text.length());}
  void finish(){flush();server.sendContent("");}
};
void handleReport(){
  if(!run.exists){server.send(200,"application/json","{\"exists\":false}");return;}
  server.setContentLength(CONTENT_LENGTH_UNKNOWN);server.send(200,"application/json; charset=utf-8","");
  ReportStream out;
  out.add(String("{\"exists\":true,\"meta\":")+runMeta()+",\"summary\":"+runSummary()+",\"sampleIntervalSeconds\":"+
    String(run.traceInterval/1000UL)+",\"samples\":[");
  for(int i=0;i<run.count;i++){
    if(i)out.add(",");TracePoint &p=run.points[i];
    out.add(String("[")+String((unsigned long)p.seconds)+","+num(p.temp)+","+quote(RUN_PHASE)+","+num(p.rate)+","+(p.valve?"true":"false")+","+num(p.ml)+"]");
  }
  out.add("]}");out.finish();
}
void handleReportCsv(){
  if(!run.exists){server.send(404,"text/plain","No run");return;}
  server.sendHeader("Content-Disposition","attachment; filename=distauto-current.csv");
  server.setContentLength(CONTENT_LENGTH_UNKNOWN);server.send(200,"text/csv; charset=utf-8","");
  ReportStream out;out.add(String("# distauto-run-v1\n#meta,")+runMeta()+"\nelapsed_s,temperature_c,phase,rate_ml_h,valve,delivered_ml\n");
  for(int i=0;i<run.count;i++){
    TracePoint &p=run.points[i];out.add(String((unsigned long)p.seconds)+","+num(p.temp)+","+RUN_PHASE+","+num(p.rate)+","+(p.valve?"1":"0")+","+num(p.ml)+"\n");
  }
  out.add(String("#summary,")+runSummary()+"\n");out.finish();
}
bool validStartStop(const StartStopSettings& p){
  return isfinite(p.close)&&p.close<tAlarm&&isfinite(p.open)&&p.open>=0&&p.open<p.close&&
    validRate(p.rate,true)&&isfinite(p.decrement)&&p.decrement>=1&&p.decrement<=50;
}
void handleSimpleConfig(){
  StartStopSettings p={argF("close"),argF("open"),argF("rate"),argF("decrement")};
  if(!validStartStop(p)||(mode!=M_IDLE&&mode!=M_STARTSTOP)){
    server.send(400,"text/plain; charset=utf-8","Перевірте температури, швидкість і декремент (1–50%); відкриття має бути нижче закриття, а закриття — нижче аварійного порога");return;
  }
  if(mode==M_STARTSTOP)valveClose();
  startStop=p;
  prefs.putFloat("stc",p.close);prefs.putFloat("sto",p.open);prefs.putFloat("str",p.rate);prefs.putFloat("std",p.decrement);
  if(mode==M_STARTSTOP){baseRate=p.rate;applyTiming();cycleStart=millis();logStateChange();}
  server.send(200,"application/json",startStopJson());
}
void handleSimpleStart(){
  if(!readyToStart())return;
  if(!validStartStop(startStop)||!validRate(startStop.rate)){
    server.send(400,"text/plain; charset=utf-8","Перевірте швидкість і температури режиму");return;
  }
  valveClose();beginRun();
  mode=M_STARTSTOP;manualStop=false;idleValveClosed=true;
  baseRate=startStop.rate;rateFactor=1;applyTiming();cycleStart=millis();
  // Старт між порогами: спершу чекаємо охолодження до температури відкриття.
  coolingBlock=temperature>startStop.open;
  logStateChange();
  setStatus("СТАРТ-СТОП: відбір","START STOP");
  server.send(200,"text/plain","OK");
}
void handleSimpleEnd(){
  if(mode!=M_STARTSTOP){server.send(409,"text/plain; charset=utf-8","Відбір не запущено");return;}
  endToIdle("зупинено вручну");server.send(200,"text/plain","OK");
}
void startStopLoop(unsigned long now){
  if(!coolingBlock&&temperature>=startStop.close){
    valveClose();coolingBlock=true;
    // Кожне температурне закриття знижує швидкість; пауза вручну та нульова швидкість — ні.
    if(!manualStop&&baseRate>0){rateFactor=fmaxf(MIN_RATE_FACTOR,rateFactor*(1-startStop.decrement/100));applyTiming();}
    logStateChange();
  }else if(coolingBlock&&temperature<=startStop.open){coolingBlock=false;cycleStart=now;logStateChange();}
  if(manualStop||coolingBlock){valveClose();cycleStart=now;}
  else if(baseRate>0)runPulse(pulsePeriod,pulseOpen);else valveClose();
  setStatus(manualStop?"ПАУЗА вручну":coolingBlock?"СТАРТ-СТОП: очікування відкриття":"СТАРТ-СТОП: відбір","START STOP");
  snprintf(infoText,sizeof(infoText),"%.0f мл/год (%.0f%%); %.1f мл",currentRate(),rateFactor*100,liveRunMl());
  snprintf(oledInfo,sizeof(oledInfo),"%.0f ml/h %.0f%%",currentRate(),rateFactor*100);
}
void handleFeatures(){
  String out=String("{\"simulator\":")+b(simulatorBuild())+",\"ota\":"+b(DISTAUTO_ENABLE_OTA&&!simulatorBuild())+",\"maxRate\":"+num(controlMaximumRate())+",\"minRate\":"+num(flowMlS*.2f)+
    ",\"startStop\":"+startStopJson()+",\"historyReady\":"+b(historyReady)+
    ",\"historyLimit\":"+String(historyBudget());
#ifndef DISTAUTO_SIMULATOR
  out+=String(",\"historyUsed\":")+String((unsigned long)(historyReady?LittleFS.usedBytes():0));
#else
  out+=",\"historyUsed\":0";
#endif
  server.send(200,"application/json; charset=utf-8",out+"}");
}
unsigned long historyId(){
  String text=server.arg("id");if(!text.length()||text.length()>9)return 0;
  for(size_t i=0;i<text.length();i++)if(text.c_str()[i]<'0'||text.c_str()[i]>'9')return 0;
  return strtoul(text.c_str(),nullptr,10);
}
void handleHistoryInit(){
#ifndef DISTAUTO_SIMULATOR
  if(mode!=M_IDLE||server.arg("confirm")!="FORMAT"){server.send(400,"text/plain","Confirmation required");return;}
  if(historyReady){server.send(409,"text/plain","Storage already initialized");return;}
  historyReady=LittleFS.format()&&LittleFS.begin(false);
  if(historyReady)LittleFS.mkdir("/history");
  server.send(historyReady?200:500,"text/plain; charset=utf-8",historyReady?"Сховище готове":"Немає доступного розділу LittleFS. Перевірте Partition Scheme");
#else
  server.send(409,"text/plain","History is disabled in the simulator");
#endif
}
#ifndef DISTAUTO_SIMULATOR
bool readHistoryLine(File& file,String& line,size_t limit){
  line="";
  while(file.available()){
    int c=file.read();if(c<0)return false;
    if(c=='\n')return true;
    if(line.length()>=limit)return false;
    if(!line.concat((char)c))return false;
  }
  return false;
}
#endif
void handleHistoryList(){
#ifndef DISTAUTO_SIMULATOR
  unsigned long before=historyId();
  std::vector<unsigned long> ids;ids.reserve(51);
  if(historyReady){
    File dir=LittleFS.open("/history");File file=dir.openNextFile();
    while(file){
      unsigned long id=0;char tail=0;
      const char* name=strrchr(file.name(),'/');name=name?name+1:file.name();
      if(sscanf(name,"run-%lu.csv%c",&id,&tail)==1&&(!before||id<before)){
        ids.push_back(id);std::sort(ids.rbegin(),ids.rend());
        if(ids.size()>50)ids.pop_back();
      }
      file.close();file=dir.openNextFile();
    }
  }
  server.setContentLength(CONTENT_LENGTH_UNKNOWN);server.send(200,"application/json; charset=utf-8","");
  ReportStream out;out.add("[");bool first=true;
  for(unsigned long id:ids){
    String path=String("/history/run-")+String(id)+".csv";File file=LittleFS.open(path.c_str());
    if(!file)continue;
    unsigned long size=file.size();String line,meta;
    bool complete=readHistoryLine(file,line,64)&&readHistoryLine(file,meta,4096);file.close();
    if(!complete||!meta.startsWith("#meta,"))continue;
    if(!first)out.add(",");first=false;
    out.add(String("{\"id\":")+String(id)+",\"bytes\":"+String(size)+",\"meta\":");
    out.add(meta.c_str()+6,meta.length()-6);out.add("}");
  }
  out.add("]");out.finish();
#else
  server.send(200,"application/json","[]");
#endif
}
void handleHistoryDownload(){
#ifndef DISTAUTO_SIMULATOR
  if(mode!=M_IDLE){server.send(409,"text/plain; charset=utf-8","Зупиніть процес перед завантаженням історії");return;}
  unsigned long id=historyId();
  if(!id||!historyReady){server.send(404,"text/plain","Not found");return;}
  if(run.active&&id==run.id)flushHistory();
  String path=String("/history/run-")+String(id)+".csv";File file=LittleFS.open(path.c_str());
  if(!file){server.send(404,"text/plain","Not found");return;}
  server.sendHeader("Content-Disposition",String("attachment; filename=run-")+String(id)+".csv");
  server.streamFile(file,"text/csv; charset=utf-8");file.close();
#else
  server.send(404,"text/plain","No historical files in the simulator");
#endif
}
void handleHistoryDelete(){
#ifndef DISTAUTO_SIMULATOR
  unsigned long id=historyId();
  if(mode!=M_IDLE||!id||!historyReady){server.send(409,"text/plain","IDLE only");return;}
  String path=String("/history/run-")+String(id)+".csv";
  server.send(LittleFS.remove(path.c_str())?200:404,"text/plain","OK");
#else
  server.send(409,"text/plain","History disabled");
#endif
}
void initRunFeatures(){
  startStop.close=prefs.getFloat("stc",startStop.close);
  startStop.open=prefs.getFloat("sto",startStop.open);
  startStop.rate=fminf(controlMaximumRate(),prefs.getFloat("str",startStop.rate));
  startStop.decrement=prefs.getFloat("std",startStop.decrement);
#ifndef DISTAUTO_SIMULATOR
  bootLog("LittleFS mount (without formatting)");
  historyReady=LittleFS.begin(false);if(historyReady)LittleFS.mkdir("/history");
  bootLog(historyReady?"LittleFS OK":"LittleFS unavailable (history disabled, continuing)");
#endif
  server.on("/features",HTTP_GET,handleFeatures);
  server.on("/simple/config",HTTP_POST,handleSimpleConfig);server.on("/simple/start",HTTP_POST,handleSimpleStart);server.on("/simple/end",HTTP_POST,handleSimpleEnd);
  server.on("/report",HTTP_GET,handleReport);server.on("/report.csv",HTTP_GET,handleReportCsv);
  server.on("/history",HTTP_GET,handleHistoryList);server.on("/history/init",HTTP_POST,handleHistoryInit);
  server.on("/history/download",HTTP_GET,handleHistoryDownload);server.on("/history/delete",HTTP_POST,handleHistoryDelete);
}
