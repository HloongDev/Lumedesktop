import test from 'node:test';
import assert from 'node:assert/strict';
import path from 'node:path';
import {fileURLToPath} from 'node:url';
import {createBridge,validHostMessage} from '../bridge.js';
import {editTaskbarStyle,validTaskbarStyles} from '../system-feature-state.js';
import {createBrowserHarness} from './component-settings-browser.mjs';
import {taskbarSnapshot} from './taskbar-fixture.mjs';

test('taskbar profiles are bounded, keep independent values and require a matching host',()=>{
  const taskbar=taskbarSnapshot(),state={taskbar},sent=[];
  const bridge=createBridge({postMessage:value=>sent.push(value)});
  assert.ok(validHostMessage(taskbar));
  assert.equal(editTaskbarStyle(state,'fullscreen','opacity',10),null);
  taskbar.styles=editTaskbarStyle(state,'enabled');
  const styles=editTaskbarStyle(state,'fullscreen','opacity',35);
  assert.equal(styles.maximized.opacity,50);
  assert.equal(taskbar.styles.fullscreen.opacity,50);
  assert.ok(bridge.send('taskbar','styles',styles));
  assert.deepEqual(sent,[{version:1,scope:'taskbar',action:'styles',styles}]);
  assert.ok(validHostMessage({...taskbar,stage:'translucenttb',effectStatus:'configured'}));
  assert.equal(validHostMessage({...taskbar,effectStatus:'configured'}),false);
  for(const bad of [{color:'#fff'},{accent:'inherit'},{accent:'glass'},{opacity:101},{blurRadius:-1},{showLine:1},{file:'other'}]){
    const changed={...styles,desktop:{...styles.desktop,...bad}};
    assert.equal(bridge.send('taskbar','styles',changed),false);
    assert.equal(validHostMessage({...taskbar,styles:changed}),false);
  }
  assert.equal(validTaskbarStyles({...styles,unknown:{}}),false);
  assert.equal(sent.length,1);
});

function install({settings,taskbar}){
  const listeners=new Set(),receive=message=>listeners.forEach(fn=>fn({data:structuredClone(message)}));
  window.profiles={pending:null,reply(failed=false){
    if(!this.pending)throw new Error('No pending taskbar edit');
    if(!failed)taskbar.styles=this.pending;
    this.pending=null;
    receive({...taskbar,revision:++taskbar.revision,stage:'translucenttb',effectStatus:'configured',error:failed?'save':''});
  }};
  window.chrome={webview:{
    addEventListener(type,fn){if(type==='message')listeners.add(fn);},
    removeEventListener(type,fn){listeners.delete(fn);},
    postMessage(command){
      if(command==='v1|ready')queueMicrotask(()=>{
        receive(settings);receive(taskbar);receive({version:1,type:'navigate',page:'taskbar'});
      });
      if(command?.scope==='app-settings'&&command.action==='snapshot')queueMicrotask(()=>receive(settings));
      if(command?.scope==='taskbar'&&command.action==='styles'){
        if(window.profiles.pending)throw new Error('Overlapping profile edits');
        window.profiles.pending=command.styles;
      }
    },
  }};
}

test('parallel taskbar profiles handle keyboard and failed acknowledgements in both languages',{
  skip:process.env.LUME_UI_BROWSER_TESTS!=='1',timeout:60000,
},async t=>{
  const harness=await createBrowserHarness(fileURLToPath(new URL('../../../build-artifacts/taskbar-styles/browser',import.meta.url)));
  try {
    for(const [width,language] of [[680,'zh-CN'],[1280,'en']])await t.test(language,async()=>{
      const page=await harness.browser.newPage({viewport:{width,height:864},reducedMotion:'reduce'});
      const errors=[];
      page.on('pageerror',error=>errors.push(error.message));
      page.setDefaultTimeout(5000);
      try {
        const settings={version:1,type:'app-settings-state',revision:1,language,autostart:false,busy:false,error:'',
          update:{status:'idle',version:'',progress:0},performanceSettings:{fullscreenBehavior:'pause',focusBehavior:'ignore',
            batteryBehavior:'ignore',powerSaverBehavior:'ignore',remoteDesktopBehavior:'pause',restartAfterLockScreen:false,
            displayPausePolicy:'per-display',algorithm:'grid'}};
        await page.addInitScript(install,{taskbar:taskbarSnapshot(),settings});
        await page.goto(harness.origin);
        const reply=failed=>page.evaluate(value=>window.profiles.reply(value),failed);
        const pending=()=>page.evaluate(()=>window.profiles.pending);
        const select=async (id,value)=>{
          await page.locator(`#taskbar-${id}`).click();
          await page.locator(`[data-select-owner="taskbar-${id}"][data-select-value="${value}"]`).click();
        };
        await page.locator('[data-action="taskbar-style-enabled"]').click();
        assert.equal((await pending()).enabled,true);
        await reply();
        assert.equal(await page.locator('[data-taskbar-profile]:visible').count(),8);
        for(const scene of ['fullscreen','maximized'])
          assert.match(await page.locator(`#taskbar-${scene}-accent`).innerText(),/亚克力|Acrylic/);
        await page.evaluate(()=>document.fonts.ready);
        await page.screenshot({path:path.join(harness.output,`${language}.png`)});
        await page.locator('[data-taskbar-profile="fullscreen"] summary').click();
        const opacity=page.locator('#taskbar-fullscreen-opacity');
        await opacity.press('ArrowRight');
        assert.equal((await pending()).fullscreen.opacity,51);
        assert.equal((await pending()).maximized.opacity,50);
        await reply();
        assert.equal(await opacity.inputValue(),'51');
        await select('visible-accent','blur');
        await reply();
        await page.locator('[data-taskbar-profile="visible"] summary').click();
        await page.locator('#taskbar-visible-blurRadius').press('End');
        assert.equal((await pending()).visible.blurRadius,750);
        await reply(true);
        assert.equal(await page.locator('#taskbar-visible-blurRadius').inputValue(),'9');
        assert.equal(await page.locator('[data-taskbar-profile] details[open]').count(),2);
        assert.equal(await page.locator('[data-select-owner="taskbar-desktop-accent"][data-select-value="inherit"]').count(),0);
        assert.equal(await opacity.inputValue(),'51');
        await page.locator('[data-action="taskbar-fullscreen-showLine"]').click();
        assert.equal((await pending()).fullscreen.showLine,true);
        await reply();
        assert.ok(await page.locator('[data-taskbar-editor]').evaluate(el=>el.scrollWidth<=el.clientWidth));
        await page.screenshot({path:path.join(harness.output,`${language}-details.png`)});
        assert.deepEqual(errors,[]);
      } finally {await page.close();}
    });
  } finally {await harness.close();}
});
