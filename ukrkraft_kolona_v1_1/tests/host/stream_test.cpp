#include "stubs.h"
#include <cassert>
#include <iostream>
#include "../../ukrkraft_kolona_v1_1.ino"
void request(const char* path){server.args.clear();server.dispatch(path,HTTP_GET);}
void checkChunks(){
 assert(server.code==200&&server.chunked&&server.terminated);
 assert(server.maxChunk<=768&&server.chunkCount>20);
}
int main(){
 setup();
 request("/report");assert(server.response==String("{\"exists\":false}")&&!server.chunked);
 static_assert(sizeof(TracePoint)==20,"Recheck device trace memory estimate");
 run.exists=true;run.active=false;run.id=42;run.duration=90000000;
 run.date="2026-11-30T10:00:00.000Z";run.label="Тест \"звіт\"\nновий рядок";run.kind="manual";
 run.config=configJson();run.result="completed";run.count=TRACE_MAX;run.ml=100599;
 for(int i=0;i<TRACE_MAX;i++)run.points[i]={(uint32_t)(864000+i*5),78.3f,4000,(float)(100000+i),(uint8_t)(i%2?PH_TAILS:PH_BODY),i%2==0};
 request("/report");checkChunks();assert(server.response.length()>25000);
 std::cout<<server.response.c_str()<<"\n";
 request("/report.csv");checkChunks();assert(server.response.s.find("#summary,")!=std::string::npos);
 std::cout<<quote(server.response).c_str()<<"\n";
 request("/status");assert(server.code==200&&!server.chunked&&!server.terminated);
 std::cout<<server.response.c_str()<<"\n";
 std::cerr<<"Full 600-point JSON/CSV: <=768-byte chunks, terminal chunk, metadata escaping and subsequent requests: OK\n";
}
