import test from 'node:test';
import assert from 'node:assert/strict';
import path from 'node:path';
import {fileURLToPath} from 'node:url';
import {createBridge,validHostMessage} from '../bridge.js';
import {createBrowserHarness} from './component-settings-browser.mjs';

const job={id:'break',title:'Lume',message:'休息一下',channel:'auto',nextAt:Date.now()+1200000,intervalMs:1800000,remaining:3};
const state={version:1,type:'agent-reminders-state',paused:false,defaultChannel:'auto',jobs:[job],action:'snapshot',error:''};

test('agent bridge only accepts reminder data and named actions',()=>{
  const sent=[],bridge=createBridge({postMessage:m=>sent.push(m)});
  assert.ok(validHostMessage(state));
  assert.ok(validHostMessage({version:1,type:'agent-reminders-changed'}));
  for(const change of [{id:'bad id'},{message:'x\n'},{nextAt:0},{channel:'web'},{remaining:-1},{intervalMs:9000}])
    assert.equal(validHostMessage({...state,jobs:[{...job,...change}]}),false);
  assert.ok(bridge.agentReminders('copyPrompt'));
  assert.ok(bridge.agentReminders('configure',{paused:true,defaultChannel:'tray'}));
  assert.ok(bridge.agentReminders('add',{mode:'after',when:'45m',message:'Hello',count:''}));
  assert.ok(bridge.agentReminders('add',{mode:'at',when:'09:30',message:'Hello',count:''}));
  assert.equal(bridge.agentReminders('copyPrompt',{path:'other.exe'}),false);
  assert.equal(bridge.agentReminders('cancel',{id:'../'}),false);
  assert.equal(bridge.agentReminders('configure',{paused:false,defaultChannel:'bad'}),false);
  assert.equal(bridge.agentReminders('add',{mode:'at',when:'24:00',message:'Hello',count:''}),false);
  assert.equal(bridge.agentReminders('run',{command:'add'}),false);
  assert.equal(sent.length,4);
});

function install({language,state}) {
  const listeners=new Set(),commands=[];
  const receive=message=>listeners.forEach(fn=>fn({data:structuredClone(message)}));
  const settings={version:1,type:'app-settings-state',revision:1,language,autostart:false,busy:false,error:'',
    update:{status:'idle',version:'',progress:0},performanceSettings:{fullscreenBehavior:'pause',focusBehavior:'ignore',
    batteryBehavior:'ignore',powerSaverBehavior:'ignore',remoteDesktopBehavior:'pause',restartAfterLockScreen:false,
    displayPausePolicy:'per-display',algorithm:'grid'}};
  window.agentFixture={commands,fail:false,replace(jobs){
    state.jobs=jobs;
    receive({version:1,type:'agent-reminders-changed'});
  }};
  window.chrome={webview:{
    addEventListener(type,fn){if(type==='message')listeners.add(fn);},
    removeEventListener(type,fn){listeners.delete(fn);},
    postMessage(command){
      if(command==='v1|ready')queueMicrotask(()=>{
        receive(settings);
        receive({version:1,type:'dynamicIsland-state',enabled:true,running:true,locked:true,
          expanded:false,focusing:false,finished:false,remaining:0,hideFullscreen:true,topmost:false,
          hover:false,autoHide:true,size:'standard',material:'none',shape:'capsule',leftWidget:0,rightWidget:0,
          screen:1,screens:[1],hoverDelayMs:300,animationSpeed:'normal',bounce:'normal',loadStatus:'loaded',error:'',result:'snapshot',saved:false});
        receive({version:1,type:'navigate',page:'dynamicIsland'});
      });
      if(command?.scope==='app-settings'&&command.action==='snapshot')queueMicrotask(()=>receive(settings));
      if(command?.scope!=='agent-reminders')return;
      commands.push(command);
      const {action,paused,defaultChannel,message,id}=command;
      const error=window.agentFixture.fail?'save-failed':'';
      window.agentFixture.fail=false;
      if(!error){
        if(action==='configure')Object.assign(state,{paused,defaultChannel});
        if(action==='cancel')state.jobs=state.jobs.filter(item=>item.id!==id);
        if(action==='add')state.jobs.push({id:'new',title:'Lume',message,channel:state.defaultChannel,
          nextAt:Date.now()+3600000,remaining:3,intervalMs:3600000});
      }
      queueMicrotask(()=>receive({...state,action,error}));
    },
  }};
}

test('agent settings and live tasks in the app', {
  skip:process.env.LUME_UI_BROWSER_TESTS!=='1',timeout:60000,
},async t=>{
  const harness=await createBrowserHarness(fileURLToPath(new URL('../../../build-artifacts/agent-reminders/browser',import.meta.url)));
  try {
    for(const [width,language] of [[1080,'zh-CN'],[680,'en']])await t.test(language,async()=>{
      const page=await harness.browser.newPage({viewport:{width,height:900},reducedMotion:'reduce'});
      const errors=[];
      page.on('pageerror',error=>errors.push(error.message));
      page.setDefaultTimeout(4500);
      try {
        const jobs=[job,{...job,id:'report',title:'日程',message:'提交周报',channel:'island',
          nextAt:Date.now()+5400000,remaining:1,intervalMs:0}];
        await page.addInitScript(install,{language,state:{...state,jobs}});
        await page.goto(harness.origin);
        const commands=()=>page.evaluate(()=>window.agentFixture.commands);
        const choose=async(selector,value)=>{
          await page.locator(selector).locator('..').locator('[data-settings-choice-trigger]').click();
          await page.locator(`[data-settings-choice-option="${value}"]`).click();
        };
        await page.locator('[data-tab="agent"]').click();
        await page.locator('[data-agent-id="report"]').waitFor();
        assert.equal((await commands()).length,1);
        await page.evaluate(()=>document.fonts.ready);
        await page.screenshot({path:path.join(harness.output,`${language}.png`)});
        await page.locator('[data-agent="copyPrompt"]').click();
        assert.equal((await commands()).at(-1).action,'copyPrompt');
        const toggle=page.locator('[data-action="agent-toggle"]');
        await toggle.click();
        assert.equal(await toggle.getAttribute('aria-checked'),'false');
        await choose('[data-agent-channel]','popup');
        await page.evaluate(()=>{window.agentFixture.fail=true;});
        await choose('[data-agent-channel]','tray');
        assert.equal(await page.locator('[data-agent-channel]').inputValue(),'popup');
        await toggle.click();
        await page.locator('[data-agent="new"]').click();
        await page.locator('input[name="message"]').fill('喝水');
        await page.evaluate(tasks=>window.agentFixture.replace(tasks),jobs);
        assert.equal(await page.evaluate(()=>document.activeElement.name),'message');
        assert.equal(await page.locator('input[name="message"]').inputValue(),'喝水');
        await choose('select[name="mode"]','every');
        await page.locator('[name="minutes"]').fill('60');
        await page.locator('[name="count"]').fill('3');
        await page.screenshot({path:path.join(harness.output,`${language}-form.png`)});
        assert.ok(await page.locator('[data-agent-reminders]').evaluate(el=>el.scrollWidth<=el.clientWidth));
        await page.locator('#agent-form [type="submit"]').click();
        assert.deepEqual((await commands()).at(-1),{version:1,scope:'agent-reminders',action:'add',message:'喝水',mode:'every',when:'60m',count:'3'});
        await page.locator('[data-agent-id="new"] [data-agent="cancel"]').click();
        assert.equal((await commands()).at(-1).action,'add');
        await page.locator('[data-agent="confirm"]').click();
        assert.equal((await commands()).at(-1).id,'new');
        await page.evaluate(row=>window.agentFixture.replace([row]),{...job,id:'external',message:'<img src=x onerror=alert(1)>'});
        assert.equal(await page.locator('[data-agent-jobs] img').count(),0);
        assert.match(await page.locator('[data-agent-id="external"]').innerText(),/<img/);
        await page.locator('[data-tab="settings"]').click();
        const before=(await commands()).length;
        await page.evaluate(()=>window.agentFixture.replace([]));
        assert.equal((await commands()).length,before);
        await page.locator('[data-tab="agent"]').click();
        await page.locator('.agent-empty').waitFor();
        assert.deepEqual(errors,[]);
      } finally {await page.close();}
    });
  } finally {await harness.close();}
});
