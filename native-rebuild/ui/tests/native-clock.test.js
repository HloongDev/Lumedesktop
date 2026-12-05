import test from 'node:test';
import assert from 'node:assert/strict';
import {createBridge, validHostMessage} from '../bridge.js';
import {initialState, reduce, settingsNotice} from '../state.js';
import {clockPage,updateClockPreview} from '../clock.js';

test('native clock reset is one atomic command and host routing is allowlisted',()=>{
  const sent=[]; const bridge=createBridge({postMessage:value=>sent.push(value)});
  assert.equal(bridge.send('clock','reset'),true);
  assert.deepEqual(sent,['v1|clock|reset']);
  assert.equal(bridge.send('clock','reset','everything'),false);
  assert.equal(validHostMessage({version:1,type:'navigate',page:'clock'}),true);
  assert.equal(validHostMessage({version:1,type:'navigate',page:'file:///bad'}),false);
});
test('native runtime state and error survive acknowledgement without false success copy',()=>{
  const clock={enabled:true,style:'mond',running:false,scale:100,x:10,y:20,alpha:255,color:0xffffff,locked:false,customColor:false};
  const message={version:1,type:'settings',clock,saved:false,error:'runtime'};
  assert.equal(validHostMessage(message),true);
  const state=reduce(initialState(),{type:'host',message});
  assert.equal(state.error,'runtime');
  assert.match(clockPage(state),/桌面时钟启动失败/);
  assert.doesNotMatch(clockPage(state),/桌面显示尚未接入/);
  assert.equal(settingsNotice('saved',{previousStatus:'saving'}),'已应用并保存');
});

test('the retired seven-segment and pixel styles are neither offered nor accepted',()=>{
  const sent=[]; const bridge=createBridge({postMessage:value=>sent.push(value)});
  for(const style of ['sevenSegment','pixel']) {
    assert.equal(bridge.send('clock','style',style),false);
    const clock={...initialState().clock,style};
    assert.equal(validHostMessage({version:1,type:'settings',clock,saved:true}),false);
  }
  const page=clockPage({clock:initialState().clock,status:'saved'});
  assert.doesNotMatch(page,/sevenSegment|"pixel"|样式六|样式七/);
  assert.deepEqual(sent,[]);
});

test('simple and large-date styles have distinct date placement and native commands',()=>{
  const sent=[]; const bridge=createBridge({postMessage:value=>sent.push(value)});
  for(const style of ['simple','largeDate']) {
    assert.equal(bridge.send('clock','style',style),true);
    const clock={...initialState().clock,style};
    assert.equal(validHostMessage({version:1,type:'settings',clock,saved:true}),true);
    const page=clockPage({clock,status:'saved'});
    assert.match(page,/样式四/); assert.match(page,/样式五/);
    const host={classList:{toggle(){}},style:{setProperty(){}},innerHTML:''};
    updateClockPreview(host,style,new Date(2026,10,26,19,10,58));
    assert.match(host.innerHTML,/19:10:58/);
    assert.match(host.innerHTML,style === 'simple' ? /11月26日 周四/ : /2026\.11\.26/);
    updateClockPreview(host,style,new Date(2027,0,1,0,0,0));
    assert.match(host.innerHTML,/00:00:00/);
    assert.match(host.innerHTML,style === 'simple' ? /1月1日 周五/ : /2027\.01\.01/);
  }
  assert.deepEqual(sent,['v1|clock|style|simple','v1|clock|style|largeDate']);
});

test('all five card clocks offer a selectable no-material option',()=>{
  for(const style of ['analogClassic','digitalCard','analogMinimal','analogSquare','cityCard']) {
    const page=clockPage({clock:{...initialState().clock,style,material:'none'},status:'saved'});
    const option=page.match(/<button\b[^>]*data-select-value="none"[^>]*>/)?.[0];
    assert.ok(option,style);
    assert.doesNotMatch(option,/\bhidden\b|\bdisabled\b/,style);
    assert.match(option,/aria-selected="true"/,style);
  }
});

test('size, position and colour are sent from the settings page',()=>{
  const sent=[]; const bridge=createBridge({postMessage:value=>sent.push(value)});
  for(const command of [['scale',50],['scale',137],['scale',300],['color'],['position'],['center'],['centerHorizontal']])
    assert.equal(bridge.send('clock',...command),true,command.join('|'));
  assert.deepEqual(sent,['v1|clock|scale|50','v1|clock|scale|137','v1|clock|scale|300','v1|clock|color','v1|clock|position','v1|clock|center','v1|clock|centerHorizontal']);
  for(const command of [['scale',49],['scale',301],['scale','100'],['scale'],['color',1],['position',0,0],['center',true]])
    assert.equal(bridge.send('clock',...command),false,command.join('|'));
  const page=clockPage({clock:{...initialState().clock,scale:120,x:10,y:20,color:0x58b3ff},status:'saved'});
  for(const text of ['id="clock-scale"','data-action="clock-position"','data-action="clock-center"','data-action="clock-centerHorizontal"','data-action="clock-color"','#58B3FF','X 10 · Y 20'])
    assert.ok(page.includes(text),text);
});
