const fs=require('fs'),vm=require('vm'),assert=require('assert/strict');
const source=fs.readFileSync(require('path').join(__dirname,'../WebPage.h'),'utf8');
const script=source.match(/<script>([\s\S]*?)<\/script>/)[1];
const elements={};
function makeElement(){return {style:{},textContent:'',disabled:false,listeners:{},children:[],files:[],clientWidth:800,_value:'',get value(){return this._value;},set value(v){this._value=String(v);},addEventListener(event,fn){this.listeners[event]=fn;},append(...nodes){this.children.push(...nodes);},replaceChildren(...nodes){this.children=nodes;},getContext(){return null;},click(){}};}
for(const match of source.matchAll(/<[a-z]+[^>]*\bid="([^"]+)"[^>]*>/g)){const el=makeElement();el.value=match[0].match(/\bvalue="([^"]*)"/)?.[1]||'';el.style.display=match[0].includes('display:none')?'none':'block';elements[match[1]]=el;}
const el=id=>{assert.ok(elements[id],`Missing element: ${id}`);return elements[id];};
const status={mode:'IDLE',temp:78,tAlarm:82,flow:5,manualStop:false,relayPin:1,voltageLevel:0,voltageOn:false};
const features={simulator:true,maxRate:4000,minRate:1,startStop:{close:78.6,open:78.1,rate:2100,decrement:12,reduce:true},historyReady:false,historyLimit:0,historyUsed:0};
const location={href:''},calls=[],storage=new Map();let startOK=true;
const context=vm.createContext({document:{documentElement:{dataset:{}},getElementById:el,createElement:makeElement},window:{devicePixelRatio:1,addEventListener(){}},setInterval(){},setTimeout(){},URL,URLSearchParams,Blob,confirm:()=>true,location,localStorage:{getItem:k=>storage.get(k)||null,setItem:(k,v)=>storage.set(k,v)},fetch:async(url,options={})=>{
 calls.push({url,...options});const values=Object.fromEntries(new URLSearchParams(options.body));
 const ok=data=>({ok:true,json:async()=>structuredClone(data),text:async()=>typeof data==='string'?data:JSON.stringify(data)});
 if(url==='/status')return ok(status);
 if(url==='/features')return ok(features);
 if(url==='/report')return ok({exists:false});
 if(url==='/simple/config'){features.startStop={close:Number(values.close),open:Number(values.open),rate:Number(values.rate),decrement:Number(values.decrement),reduce:true};return ok(features.startStop);}
 if(url==='/simple/start'){if(!startOK)return {ok:false,text:async()=>'Перевірте датчик'};status.mode='STARTSTOP';return ok('OK');}
 if(url==='/simple/end'){status.mode='IDLE';return ok('OK');}
 if(url==='/relay/test'){status.mode=values.state==='end'?'IDLE':'TEST';return ok('OK');}
 if(url.startsWith('/stop?')){status.manualStop=url.endsWith('1');return ok('OK');}
 if(url==='/set')return ok('OK');
 throw Error('Unexpected request: '+url);
}});
const run=code=>vm.runInContext(code,context);
(async()=>{
 new vm.Script(script);
 for(const [,id] of script.matchAll(/\$\('([^']+)'\)/g))el(id);
 for(const [,fn] of source.matchAll(/on(?:click|input)="(\w+)\(/g))assert.ok(script.includes('function '+fn+'('),`Missing handler: ${fn}`);
 run(script);await run('boot()');assert.equal(el('appMessage').textContent,'');
 assert.equal(el('simpleClose').value,'78.6');assert.equal(el('simpleOpen').value,'78.1');assert.equal(el('simpleDecrement').value,'12');assert.equal(el('startStopRateNumber').value,'2100');
 assert.equal(el('flowHour').value,'18000.00');assert.equal(el('historyCard').style.display,'none');assert.equal(el('pause').style.display,'none');
 assert.ok(!elements.simpleReduce&&!elements.home&&!elements.manual);
 startOK=false;await run('startSimple()');assert.equal(el('appMessage').textContent,'Перевірте датчик');assert.equal(status.mode,'IDLE');startOK=true;
 el('startStopRateNumber').value='1750';el('startStopRateNumber').listeners.input();assert.equal(el('startStopRate').value,'1750');el('simpleDecrement').value='15';
 await run('startSimple()');assert.equal(status.mode,'STARTSTOP');assert.equal(features.startStop.rate,1750);assert.equal(features.startStop.decrement,15);
 assert.ok(calls.findLast(c=>c.url==='/simple/start').body.get('date').endsWith('Z'));
 assert.equal(el('startSimple').disabled,true);assert.equal(el('saveSimple').disabled,false);assert.equal(el('relayOff').disabled,true);assert.equal(el('updateFirmware').disabled,true);run('openUpdate()');assert.equal(location.href,'');assert.equal(el('end').style.display,'block');
 el('startStopRate').value='1500';el('startStopRate').listeners.input();await el('startStopRate').listeners.change();assert.equal(features.startStop.rate,1500);assert.equal(el('startStopRateNumber').value,'1500');
 await run('togglePause()');assert.equal(el('pause').textContent,'Продовжити');await run('togglePause()');assert.equal(el('pause').textContent,'Пауза');
 await run('endProcess()');assert.equal(status.mode,'IDLE');assert.equal(el('end').style.display,'none');
 el('startStopRateNumber').value='4001';el('startStopRateNumber').listeners.input();assert.throws(()=>run("readRate('startStopRate')"),/4000/);
 const before=calls.length;await run('startSimple()');assert.equal(status.mode,'IDLE');assert.equal(calls.length,before);
 await run("relayTest('on')");assert.equal(el('relayEnd').style.display,'block');assert.equal(el('startSimple').disabled,true);await run("relayTest('end')");assert.equal(el('startSimple').disabled,false);
 assert.equal(el('updateCard').style.display,'none');features.ota=true;await run('loadFeatures()');assert.equal(el('updateCard').style.display,'block');run('openUpdate()');assert.equal(location.href,'/update');
 await run('saveGlobal()');assert.deepEqual([...calls.findLast(c=>c.url==='/set').body.keys()],['talarm','flow']);
 const csv='# distauto-run-v1\n#meta,{"schema":1,"label":"Тест","parameters":{}}\nelapsed_s,temperature_c,phase,rate_ml_h,valve,delivered_ml\n0,78.00,HEADS,400,1,0\n5,78.20,HEADS,400,0,1\n';
 context.csv=csv;assert.equal(run('parseReportCsv(csv).summary.deliveredMl'),1);assert.equal(run('parseReportCsv(csv).samples.length'),2);run('renderReport(parseReportCsv(csv))'); // CSV повної версії
 context.partial=csv+'10,78.3,HEADS,400\n#summary,{';assert.equal(run('parseReportCsv(partial).summary.deliveredMl'),1);
 console.log('Web: handlers and elements, stored settings, start/pause/stop, live rate, relay test, global settings and portable CSV: OK');
})().catch(e=>{console.error(e);process.exitCode=1;});
