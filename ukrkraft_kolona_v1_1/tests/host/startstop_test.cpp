#include "stubs.h"
#include <cassert>
#include <iostream>
#include "../../ukrkraft_kolona_v1_1.ino"
using Args=std::map<std::string,String>;
void tick(unsigned long ms){while(ms){auto n=std::min(ms,10UL);fakeNow+=n;ms-=n;loop();}}
void call(const char* path,Args args={},int method=HTTP_POST){server.args=args;server.dispatch(path,method);}
void temp(float value){fakeTemperature=value;tick(2000);}
bool near(float a,float b){return fabsf(a-b)<.0001f;}
Args settings(const char* key="",const char* value=""){
 Args a={{"close","78.5"},{"open","78.2"},{"rate","2000"},{"decrement","10"}};if(*key)a[key]=value;return a;
}
void config(const char* key="",const char* value=""){call("/simple/config",settings(key,value));assert(server.code==200);}
void start(){call("/simple/start",{{"date","2026-11-20T08:00:00.000Z"}});}
int main(){
 setup();tick(2000);assert(controlMaximumRate()==4000);
 call("/simple/end");assert(server.code==409);call("/stop",{{"on","1"}},HTTP_GET);assert(server.code==409&&!manualStop);
 // The decrement cannot be switched off, even by a client of the full version.
 config("reduce","0");temp(78.3);start();
 assert(server.code==200&&mode==M_STARTSTOP);auto id=run.id;
 start();assert(server.code==409&&run.id==id);
 call("/set",{{"talarm","82"},{"flow","5"}});assert(server.code==400);
 call("/calib/test",{{"sec","1"}},HTTP_GET);assert(server.code==409);
 tick(30000);assert(coolingBlock&&!valveIsOpen&&liveRunMl()==0); // Start inside band: wait for lower threshold.
 temp(78.2);tick(20000);assert(!coolingBlock&&liveRunMl()>0&&rateFactor==1);
 temp(78.5);assert(coolingBlock&&!valveIsOpen&&relayLevel==LOW&&near(rateFactor,.9f));
 float ml=liveRunMl();tick(30000);assert(liveRunMl()==ml&&near(rateFactor,.9f)); // Once per closing.
 temp(78.3);assert(coolingBlock&&!valveIsOpen); // Inside the band the valve stays closed.
 temp(78.2);assert(near(currentRate(),1800));
 unsigned long opened=0;for(int i=0;i<6000;i++){tick(10);opened+=valveIsOpen?10:0;} // Real pulse width follows the decrement.
 assert(fabsf(opened/1000.0f*flowMlS-1800/60.0f)<.6f);
 temp(78.5);assert(near(rateFactor,.81f));
 for(int i=0;i<12;i++){temp(78.2);temp(78.5);}assert(rateFactor==MIN_RATE_FACTOR);
 call("/simple/end");assert(mode==M_IDLE&&!run.active&&!valveIsOpen&&run.id==id);tick(2000);assert(relayLevel==LOW);
 call("/report",{},HTTP_GET);std::cout<<server.response.c_str()<<"\n";
 // A new run starts at the full rate; a manual pause must not decrement.
 temp(78);start();tick(10000);assert(rateFactor==1&&run.id!=id&&liveRunMl()>0);
 call("/stop",{{"on","1"}},HTTP_GET);ml=liveRunMl();temp(78.5);assert(rateFactor==1&&!valveIsOpen);temp(78);tick(10000);assert(liveRunMl()==ml);
 call("/stop",{{"on","0"}},HTTP_GET);tick(10000);assert(liveRunMl()>ml);
 // Live settings keep the accumulated decrement; zero rate closes the valve without ending the run.
 temp(78.5);temp(78);config("rate","3000");assert(near(currentRate(),2700));
 config("rate","0");ml=liveRunMl();temp(78.5);temp(78);tick(10000);assert(!valveIsOpen&&liveRunMl()==ml&&near(rateFactor,.9f)&&run.active);
 config("rate","2000");tick(10000);assert(liveRunMl()>ml);
 fakeSensorConnected=false;tick(7000);assert(!run.active&&mode==M_IDLE&&!valveIsOpen&&run.result==String("помилка датчика"));
 start();assert(server.code==400&&mode==M_IDLE);
 fakeSensorConnected=true;temp(78);start();tick(5000);temp(82);assert(!run.active&&mode==M_IDLE&&!valveIsOpen&&run.result==String("перегрів"));
 start();assert(server.code==400);temp(78);
 // OTA writes flash outside loop(): the run must end with the valve closed first.
 start();tick(100);assert(valveIsOpen);ElegantOTA.start();assert(!run.active&&mode==M_IDLE&&!valveIsOpen&&relayLevel==LOW&&run.result==String("оновлення прошивки"));
 const char* bad[][2]={{"open","78.5"},{"open","-1"},{"close","82"},{"close","x"},{"rate","4001"},{"rate","-1"},{"decrement","0"},{"decrement","51"},{"decrement",""}};
 for(auto& v:bad){call("/simple/config",settings(v[0],v[1]));assert(server.code==400&&near(startStop.close,78.5f)&&startStop.rate==2000);}
 config("rate","0");start();assert(server.code==400&&mode==M_IDLE);config();
 call("/set",{{"talarm","78.5"},{"flow","5"}});assert(server.code==400&&tAlarm==82); // Alarm must stay above closing.
 call("/set",{{"talarm","85,5"},{"flow","2.5"}});assert(server.code==200&&near(tAlarm,85.5f)&&flowMlS==2.5f);
 call("/calib/save",{{"sec","10"},{"ml","50"}},HTTP_GET);assert(server.code==200&&flowMlS==5);
 for(const char* path:{"/auto/start","/manual/start","/recipe/plan","/preset/save"}){server.code=0;call(path);assert(server.code!=200);}
 call("/features",{},HTTP_GET);std::cout<<server.response.c_str()<<"\n";
 call("/status",{},HTTP_GET);std::cout<<server.response.c_str()<<"\n";
 std::cerr<<"Start-stop: thresholds, start in band, decrement per closing/floor/pulse width, pause, live settings, zero rate, sensor fault, overheat and validation: OK\n";
}
