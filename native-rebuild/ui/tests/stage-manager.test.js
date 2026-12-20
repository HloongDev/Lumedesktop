import test,{afterEach} from 'node:test';
import assert from 'node:assert/strict';
import {modules} from '../catalog.js';
import {createBridge,validHostMessage} from '../bridge.js';
import {setLanguage} from '../localization.js';
import {initialState,reduce} from '../state.js';
import {stageManagerPage,stageManagerStatus,validStageManagerState} from '../stage-manager.js';

afterEach(()=>setLanguage('zh-CN'));

const validState=(overrides={})=>({
  version:1,
  type:'stage-manager-state',
  enabled:true,
  running:true,
  visible:true,
  side:'left',
  stripWidth:196,
  maxCards:5,
  grouping:'app',
  minimizeInactive:true,
  autoHideOnOverlap:true,
  livePreview:false,
  livePreviewStatus:'off',
  screen:0,
  screenCount:1,
  groupCount:2,
  loadStatus:'loaded',
  error:'',
  result:'applied',
  saved:true,
  ...overrides,
});

test('Stage Manager is listed in desktop modules',()=>{
  assert.ok(modules.some(item=>item.id==='stageManager'&&item.toggle===true&&!item.hidden));
});

test('Stage Manager host state validation and reducer transitions work cleanly',()=>{
  const msg=validState();
  assert.equal(validStageManagerState(msg),true);
  assert.equal(validHostMessage(msg),true);
  assert.equal(validStageManagerState(validState({stripWidth:50})),false);
  assert.equal(validStageManagerState(validState({maxCards:9})),false);
  assert.equal(validStageManagerState(validState({side:'top'})),false);
  assert.equal(validStageManagerState(validState({livePreviewStatus:'bogus'})),false);

  let state=initialState();
  assert.equal(state.stageManagerStatus,'loading');
  state=reduce(state,{type:'request',scope:'stageManager',key:'enabled',value:true});
  assert.equal(state.stageManagerStatus,'saving');
  state=reduce(state,{type:'host',message:msg});
  assert.equal(state.stageManagerStatus,'saved');
  assert.equal(state.stageManager.enabled,true);
  assert.equal(state.stageManager.groupCount,2);

  state=reduce(state,{type:'host',message:validState({livePreview:true,livePreviewStatus:'permission-required',saved:false,result:'snapshot'})});
  assert.match(stageManagerStatus(state),/无边框捕获权限/);

  state=reduce(state,{type:'host',message:validState({error:'runtime',saved:false,result:'snapshot'})});
  assert.equal(state.stageManagerStatus,'error');
  assert.match(stageManagerStatus(state),/台前调度/);

  const markup=stageManagerPage(state,'settings');
  assert.match(markup,/stageManager-side/);
  assert.match(markup,/stageManager-grouping/);
  assert.match(markup,/stageManager-width/);
  assert.match(markup,/stageManager-maxCards/);
  assert.match(markup,/stageManager-livePreview/);
  assert.match(markup,/stageManager-autoHideOnOverlap/);
  assert.doesNotMatch(markup,/data-glass-settings/);
});

test('Stage Manager bridge validates outbound commands strictly',()=>{
  const posted=[];
  const bridge=createBridge({postMessage:m=>posted.push(m),addEventListener(){}},()=>{});
  assert.equal(bridge.send('stageManager','enabled',true),true);
  assert.equal(bridge.send('stageManager','side','right'),true);
  assert.equal(bridge.send('stageManager','grouping','window'),true);
  assert.equal(bridge.send('stageManager','width',220),true);
  assert.equal(bridge.send('stageManager','maxCards',6),true);
  assert.equal(bridge.send('stageManager','minimizeInactive',false),true);
  assert.equal(bridge.send('stageManager','autoHideOnOverlap',false),true);
  assert.equal(bridge.send('stageManager','livePreview',true),true);
  assert.equal(bridge.send('stageManager','reset'),true);

  assert.equal(bridge.send('stageManager','width',999),false);
  assert.equal(bridge.send('stageManager','maxCards',2),false);
  assert.equal(bridge.send('stageManager','side','bottom'),false);
  assert.equal(bridge.send('stageManager','material','liquid-glass'),false);
  assert.equal(posted.length,9);
  assert.equal(posted[0],'v1|stageManager|enabled|true');
  assert.equal(posted[3],'v1|stageManager|width|220');
  assert.equal(posted[7],'v1|stageManager|livePreview|true');
  assert.equal(posted[8],'v1|stageManager|reset');
});

test('Stage Manager settings, details, and statuses localize cleanly in English and keep selectors',()=>{
  const selectors=html=>html.match(/\b(?:class|id|data-(?!range-unit\b)[\w-]+|role|style|value|min|max|step|aria-(?:checked|selected|current|expanded|controls))="[^"]*"/g);
  const base=reduce(initialState(),{type:'host',message:validState()});
  const zhSettings=stageManagerPage(base,'settings');
  const zhDetails=stageManagerPage(base,'details');

  setLanguage('en');
  const enSettings=stageManagerPage(base,'settings');
  const enDetails=stageManagerPage(base,'details');
  assert.doesNotMatch(enSettings,/[\u3400-\u9fff]/u);
  assert.doesNotMatch(enDetails,/[\u3400-\u9fff]/u);
  assert.doesNotMatch(enSettings,/>Enable widget<|>Enable feature</);
  for(const label of ['Stage Manager','Screen edge','Window grouping','Card width','Visible cards','Live preview (GPU)','Restore defaults']) {
    assert.ok(enSettings.includes(label),label);
  }
  assert.deepEqual(selectors(enSettings),selectors(zhSettings));
  assert.deepEqual(selectors(enDetails),selectors(zhDetails));

  const permState=reduce(initialState(),{type:'host',message:validState({livePreview:true,livePreviewStatus:'permission-required',saved:false,result:'snapshot'})});
  assert.match(stageManagerStatus(permState),/borderless capture permission/i);
  assert.doesNotMatch(stageManagerStatus(permState),/[\u3400-\u9fff]/u);

  const errState=reduce(initialState(),{type:'host',message:validState({error:'runtime',saved:false,result:'snapshot'})});
  assert.match(stageManagerStatus(errState),/Could not start Stage Manager/i);
  assert.doesNotMatch(stageManagerStatus(errState),/[\u3400-\u9fff]/u);
});
