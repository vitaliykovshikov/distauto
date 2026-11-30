#include "stubs.h"
#include <cassert>
#include <iostream>
#include "../../ukrkraft_kolona_v1_1.ino"
void post(const char* path,const char* k,const char* v){server.args.clear();server.args[k]=v;server.dispatch(path,HTTP_POST);}
int main(){
 setup();loop();
 // Boot idle: no voltage on the NO valve; default Active-LOW relay -> pin HIGH.
 assert(mode==M_IDLE&&relayLevel==HIGH);
 post("/relay/test","state","on");assert(server.code==200&&mode==M_TEST);loop();assert(relayLevel==LOW);
 fakeSensorConnected=false;for(int i=0;i<10;i++){fakeNow+=1000;loop();} // test works without the sensor
 assert(mode==M_TEST&&relayLevel==LOW);
 post("/relay/test","state","off");loop();assert(relayLevel==HIGH&&mode==M_TEST);
 post("/manual/start","profile","0");assert(server.code!=200&&mode==M_TEST); // no runs during the test
 post("/relay/polarity","level","HIGH");assert(server.code==200&&relayLevel==LOW); // voltage still off, inverted pin
 post("/relay/test","state","on");loop();assert(relayLevel==HIGH);
 post("/relay/test","state","end");loop();assert(mode==M_IDLE&&relayLevel==LOW); // back to idle: voltage off
 post("/relay/polarity","level","LOW");loop();assert(relayLevel==HIGH);
 post("/relay/polarity","level","bad");assert(server.code==400);
 server.args.clear();server.dispatch("/status",HTTP_GET);
 std::cout<<server.response.c_str()<<"\n";
 std::cerr<<"Relay test: voltage off/on, polarity switch, no sensor required, runs blocked during test: OK\n";
}
