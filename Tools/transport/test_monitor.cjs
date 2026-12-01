const fs=require('fs'), vm=require('vm'), assert=require('assert');
const html=fs.readFileSync(require('path').join(__dirname,'index.html'),'utf8');
const source=html.match(/<script>([\s\S]*?)<\/script>/)[1];
class Element{constructor(){this.children=[];this.value='';this.style={};this.valueAsNumber=150;}get options(){return this.children;}replaceChildren(...x){this.children=x;if(x.length&&x[0].value!==undefined)this.value=x[0].value;}append(...x){this.children.push(...x);}}
const elements={};for(const match of html.matchAll(/id="([^"]+)"/g)){assert(!elements[match[1]],'Duplicate id '+match[1]);elements[match[1]]=new Element();}
elements.zone.value='A';elements.inboundItem.value='입고 자재';
const sample={online:true,snapshot:{message:'대기',pallets:[{id:'IN-TEST',location:'INBOUND-01 / 입고 대기'}],areas:[],battery:{percent:80,state:'idle',test_adjustment_allowed:true,message:'정상',time_scale:1}},slots:[{id:'A-01',occupied:false},{id:'OUTBOUND-01',kind:'outbound',occupied:false}],jobs:[],receipts:[{id:'receipt',pallet:'IN-TEST',item:'상자',mass:150,bay:'INBOUND-01',status:'spawned'}]};
const calls=[];
const ctx={document:{getElementById:id=>{assert(elements[id],id);return elements[id]},createElement:()=>new Element()},Option:function(label,value){this.label=label;this.value=value},fetch:async(url,args)=>{calls.push([url,args]);return {ok:true,json:async()=>args?{pallet:'IN-NEW',bay:'INBOUND-02'}:sample}},setInterval:()=>{}};
vm.runInNewContext(source,ctx);
setTimeout(async()=>{try{assert.equal(elements.receipts.children.length,1);assert.equal(elements.outboundBay.value,'OUTBOUND-01');assert.equal(elements.destination.value,'A-01');await elements.inboundForm.onsubmit({preventDefault(){}});assert(calls.some(c=>c[0]==='/api/inbound'));await elements.outboundForm.onsubmit({preventDefault(){}});const request=calls.find(c=>c[0]==='/api/jobs');assert.equal(JSON.parse(request[1].body).destination,'OUTBOUND-01');console.log('MONITOR_SMOKE_CHECK: inbound and outbound forms render and submit correctly');}catch(e){console.error(e);process.exitCode=1;}},20);
