import {toggle} from './dom.js';
import {settingsFrame,settingsGroup,settingsSelect,syncSettingsSelect,syncSettingsControlBusy,settingsReset} from './settings-frame.js';
import {taskbarDisplayedPreferences} from './state.js';
import {settingsRange,syncSettingsRange} from './settings-range.js';
import {t} from './localization.js';

const errors=()=>({
  load:t('任务栏配置读取失败，尚未应用设置','Could not load taskbar settings. Settings have not been applied.'),
  save:t('任务栏设置保存失败，尚未确认应用结果','Could not save taskbar settings. Application is not confirmed.'),
  busy:t('任务栏服务正在处理其他请求，请稍后重试','The taskbar service is busy. Please try again later.'),
  unsupported:t('当前系统不支持此任务栏透明效果','Taskbar transparency is not supported on this system.'),
  'missing-payload':t('任务栏透明组件缺失，请检查安装文件','The taskbar transparency component is missing. Check the installation files.'),
  'payload-integrity':t('任务栏透明组件校验失败，请修复安装文件','Taskbar component verification failed. Repair the installation files.'),
  conflict:t('其他任务栏工具正在占用任务栏，请关闭冲突工具后重试','Another tool is controlling the taskbar. Close it and try again.'),
  discover:t('尚未找到 Windows 任务栏，正在等待桌面就绪','Windows taskbar not found. Waiting for the desktop.'),
  'read-appearance':t('无法读取任务栏原始外观，尚未应用透明效果','Could not read the original taskbar appearance. Transparency has not been applied.'),
  'apply-appearance':t('任务栏透明效果应用失败，请重试','Could not apply taskbar transparency. Please try again.'),
  'read-auto-hide':t('无法读取任务栏自动隐藏状态，请重试','Could not read the taskbar auto-hide state. Please try again.'),
  'apply-auto-hide':t('任务栏自动隐藏设置应用失败，请重试','Could not apply taskbar auto-hide. Please try again.'),
  'read-visibility':t('无法读取任务栏原始显示状态，尚未完全隐藏','Could not read the original taskbar visibility. Complete hiding has not been applied.'),
  'apply-visibility':t('任务栏完全隐藏失败，请重试','Could not completely hide the taskbar. Please try again.'),
  'core-start':t('任务栏透明服务启动失败，请检查安装文件','Could not start the taskbar transparency service. Check the installation files.'),
  'framework-install':t('任务栏所需的 Windows 框架安装失败，请重新启用功能；若仍失败，请导出问题反馈报告','Could not install the Windows frameworks required by the taskbar. Enable the feature again; if it still fails, export a diagnostic report.'),
  'core-exited':t('任务栏透明服务意外退出，效果尚未恢复','The taskbar transparency service exited unexpectedly. Appearance has not been restored.'),
  'core-access-denied':t('任务栏透明服务接入系统任务栏时被拒绝访问（0x80070005），已停止自动重试，请导出问题反馈报告','The taskbar transparency service was denied access to the Windows taskbar (0x80070005). Automatic retries have stopped. Export a diagnostic report.'),
  'core-restart-required':t('任务栏接入模块需要重新加载，已停止自动重试。请保存工作后重启 Windows，再启动当前版本的 Lume','The taskbar integration module must be reloaded. Automatic retries have stopped. Save your work and restart Windows, then start the current Lume version.'),
  'core-attach-timeout':t('任务栏接入系统 XAML 超时（0x80070102），已停止自动重试，请导出问题反馈报告','Connecting to the Windows taskbar XAML timed out (0x80070102). Automatic retries have stopped. Export a diagnostic report.'),
  'core-failure':t('任务栏透明服务运行失败，已停止自动重试；请重新启用功能后再试','The taskbar transparency service failed. Automatic retries have stopped; enable the feature again to retry.'),
  'core-effect-unconfirmed':t('任务栏服务正在运行，但尚未确认背景透明效果，请导出问题反馈报告','The taskbar service is running, but background transparency is not confirmed. Export a diagnostic report.'),
  'core-stop':t('任务栏透明服务尚未停止，请再次关闭功能重试','The taskbar transparency service has not stopped. Try disabling it again.'),
  cancelled:t('任务栏操作已取消，尚未确认应用结果','Taskbar operation cancelled. Application is not confirmed.'),
  recovery:t('原任务栏设置尚未完全恢复，请再次关闭功能重试','Original taskbar settings are not fully restored. Try disabling the feature again.'),
  watch:t('任务栏状态监听失败，请重新启用功能','Could not monitor taskbar state. Enable the feature again.'),
  'system-effects-disabled':t('当前运行模式未允许修改系统任务栏','The current mode does not allow changes to the system taskbar.'),
  runtime:t('任务栏服务启动失败，请重新启用功能','Could not start the taskbar service. Enable the feature again.'),
});
export function taskbarStatus(state) {
  if(state.taskbarStatus==='loading')return t('正在读取任务栏设置...','Loading taskbar settings...');
  if(state.taskbarStatus==='unavailable')return t('桌面宿主未连接，任务栏设置未应用','Desktop host disconnected. Taskbar settings have not been applied.');
  if(state.taskbarStatus==='saving')return '';
  const messages=errors();
  let message=messages[state.taskbarError] || '';
  const hiding=(state.taskbar.enabled && state.taskbar.autoHideTaskbar) || state.taskbar.autoHideDemand;
  const hideApplied=hiding && state.taskbar.hideApplied && state.taskbar.effectiveAutoHide;
  const hideMessage=state.taskbar.fullyHidden?t('任务栏完全隐藏已应用','Complete taskbar hiding is applied'):
    state.taskbar.autoHideDemand && !state.taskbar.autoHideTaskbar?t('Dock 请求的任务栏自动隐藏已应用','Taskbar auto-hide requested by Dock is applied'):
      t('任务栏自动隐藏已应用','Taskbar auto-hide is applied');
  if(!message && state.taskbarLoadStatus==='failed')message=messages.load;
  // "Not fully restored" only applies when the feature is off. While it is on,
  // show the actual apply failure, including failures awaiting explicit retry.
  if(state.taskbar.pendingRecovery && !state.taskbar.enabled) {
    const recovery=messages.recovery;
    return message && message!==recovery ? `${message}${t('；','; ')}${recovery}` : recovery;
  }
  if(message)return hideApplied?`${message}${t('；','; ')}${hideMessage}`:message;
  if(state.taskbar.enabled && !state.taskbar.running)return t('任务栏服务未运行，尚未应用设置，请重新启用','The taskbar service is not running. Settings have not been applied. Enable it again.');
  if(!state.taskbar.enabled && state.taskbar.running && !state.taskbar.autoHideDemand)return t('任务栏服务尚未停止，请再次关闭功能重试','The taskbar service has not stopped. Try disabling it again.');
  if(state.taskbar.enabled && state.taskbar.transparentTaskbar && state.taskbar.effectStatus==='configured')
    return t('配置已交给 TranslucentTB，实际效果取决于 Windows。','Settings sent to TranslucentTB. Appearance depends on Windows.');
  if(state.taskbar.enabled && state.taskbar.transparentTaskbar && state.taskbar.effectStatus!=='applied') {
    const transparent=state.taskbar.effectStatus==='failed'?t('任务栏背景透明效果应用失败，请导出问题反馈报告','Taskbar background transparency failed. Export a diagnostic report.'):
      t('任务栏服务正在运行，正在等待背景透明效果确认','The taskbar service is running. Waiting for background transparency confirmation.');
    return hideApplied?`${transparent}${t('；','; ')}${hideMessage}`:transparent;
  }
  if(hiding && !hideApplied)return t('正在等待任务栏隐藏效果确认','Waiting for taskbar hiding confirmation.');
  if(hideApplied && !state.taskbar.enabled)return hideMessage;
  if(state.taskbarStatus==='applied')return state.taskbar.enabled?t('任务栏设置已应用','Taskbar settings applied'):t('已关闭功能，原任务栏设置已恢复','Feature disabled. Original taskbar settings restored.');
  return '';
}
export function taskbarNotice(state,{previousStatus,hasInlineStatus=false}={}) {
  if(hasInlineStatus)return null;
  if(['error','unavailable'].includes(state.taskbarStatus))return taskbarStatus(state);
  if(state.taskbarStatus==='applied' && previousStatus==='saving')return taskbarStatus(state);
  return null;
}
const sceneOptions=()=>[
  ['desktop',t('在桌面时','Desktop'),'M3 4h18v13H3z M12 17v3m-5 0h10'],
  ['visible',t('打开任意窗口时','Visible window'),'M3 4h18v16H3z M3 9h18 M6 6.5h1m2 0h1'],
  ['maximized',t('窗口最大化时','Maximized window'),'M4 14v6h6m4-16h6v6M4 20l7-7m9-9-7 7'],
  ['fullscreen',t('前台应用全屏时','Full-screen app'),'M9 4H4v5m11-5h5v5m0 6v5h-5M4 15v5h5'],
  ['start',t('打开开始菜单时','Start menu open'),'M4 4h6v6H4z M14 4h6v6h-6z M4 14h6v6H4z M14 14h6v6h-6z'],
  ['search',t('打开搜索菜单时','Search open'),'M16 10a6 6 0 1 1-12 0 6 6 0 0 1 12 0m-1.5 4.5L21 21'],
  ['taskView',t('打开任务视图时','Task view open'),'M3 4h13v10H3z M8 17v3h13V10h-2'],
  ['battery',t('节电模式下','Battery saver'),'M3 7h16v10H3z M21 10v4 M6 10v4m3-4v4'],
];
const accentOptions=scene=>[
  ...(scene==='desktop'?[]:[['inherit',t('不单独设置','No override')]]),
  ['normal',t('系统默认','System default')],['clear',t('透明','Clear')],['opaque',t('纯色','Opaque')],
  ['blur',t('模糊','Blur')],['acrylic',t('亚克力','Acrylic')],
];
function styleSwitch(action,label,active,busy) {
  return `<div class="setting-row"><label>${label}</label>${toggle(active,label,action,busy)}</div>`;
}
function profileRow([scene,label,icon],style,busy) {
  const id=`taskbar-${scene}`;
  const range=(key,text,max,unit)=>`<div class="setting-row" data-taskbar-option="${key}">
    ${settingsRange(`${id}-${key}`,text,style[key],0,max,unit,busy,'taskbar',`style.${scene}.${key}`)}</div>`;
  return `<section class="taskbar-profile" data-taskbar-profile="${scene}">
    <details>
      <summary>
        <svg aria-hidden="true" width="18" height="18" viewBox="0 0 24 24"><path d="${icon}"/></svg>
        ${label}
      </summary>
      <div class="taskbar-profile__body">
        <p data-taskbar-option="inherit">${t('选择一种材质，为这个场景单独设置任务栏。','Select a material to customize this profile.')}</p>
        <div class="setting-row" data-taskbar-option="color">
          <label for="${id}-color">${t('叠加颜色','Tint color')}</label>
          <label class="calendar-color-control"><span class="calendar-color-value">${style.color.toUpperCase()}</span>
            <input id="${id}-color" type="color" aria-label="${t('叠加颜色','Tint color')}" value="${style.color}" ${busy?'disabled':''}>
          </label>
        </div>
        ${range('opacity',t('颜色不透明度','Tint opacity'),100,'%')}
        ${range('blurRadius',t('模糊半径','Blur radius'),750,' px')}
        <div data-taskbar-option="details">
          ${styleSwitch(`${id}-showLine`,t('显示分隔线','Show border'),style.showLine,busy)}
          ${styleSwitch(`${id}-showPeek`,t('显示桌面按钮','Show desktop button'),style.showPeek,busy)}
        </div>
      </div>
    </details>
    ${settingsSelect(`${id}-accent`,label,style.accent,accentOptions(scene),busy)}
  </section>`;
}
function styleEditor(styles,busy) {
  return settingsGroup(
    styleSwitch('taskbar-style-enabled',t('TranslucentTB 分场景样式','TranslucentTB profiles'),styles.enabled,busy)+
    `<div data-taskbar-editor ${styles.enabled?'':'hidden'}>
      <p class="taskbar-profile-hint">${t('各场景独立生效，点击场景可调整颜色等细节。','Profiles apply independently. Expand a profile to adjust its color and other details.')}</p>
      ${sceneOptions().map(row=>profileRow(row,styles[row[0]],busy)).join('')}
    </div>`);
}
function syncStyleEditor(root,p,busy) {
  const panel=root.querySelector('[data-taskbar-styles]');
  if(!panel)return;
  panel.hidden=!p.styles || !p.transparentTaskbar;
  if(panel.hidden)return;
  if(!panel.querySelector('[data-taskbar-editor]'))panel.innerHTML=styleEditor(p.styles,busy);
  const syncToggle=(id,value)=>{
    const button=panel.querySelector(`[data-action="${id}"]`);
    button.classList.toggle('checked',value);
    button.setAttribute('aria-checked',String(value));
    syncSettingsControlBusy(button,busy);
  };
  syncToggle('taskbar-style-enabled',p.styles.enabled);
  panel.querySelector('[data-taskbar-editor]').hidden=!p.styles.enabled;
  if(!p.styles.enabled)return;
  for(const row of panel.querySelectorAll('[data-taskbar-profile]')){
    const scene=row.dataset.taskbarProfile,id=`taskbar-${scene}`,style=p.styles[scene];
    const tinted=['clear','acrylic','blur','opaque'].includes(style.accent);
    const visible={inherit:style.accent==='inherit',color:tinted,opacity:tinted&&style.accent!=='opaque',
      blurRadius:style.accent==='blur',details:style.accent!=='inherit'};
    for(const option of row.querySelectorAll('[data-taskbar-option]'))option.hidden=!visible[option.dataset.taskbarOption];
    syncSettingsSelect(row,`${id}-accent`,style.accent,accentOptions(scene),busy);
    for(const key of ['showLine','showPeek'])syncToggle(`${id}-${key}`,style[key]);
    const color=row.querySelector('input[type="color"]');
    color.value=style.color;
    row.querySelector('.calendar-color-value').textContent=style.color.toUpperCase();
    syncSettingsControlBusy(color,busy);
    syncSettingsRange(row,`${id}-opacity`,style.opacity,0,100,'%',busy);
    syncSettingsRange(row,`${id}-blurRadius`,style.blurRadius,0,750,' px',busy);
  }
}
export function taskbarPage(state,tab='settings') {
  const p=taskbarDisplayedPreferences(state),busy=['saving','loading'].includes(state.taskbarStatus);
  const row=(label,action,value)=>`<div class="setting-row"><label>${label}</label>${toggle(value,label,`taskbar-${action}`,busy)}</div>`;
  const body=tab==='settings'?
    settingsGroup(row(t('任务栏透明化','Taskbar transparency'),'transparent',p.transparentTaskbar))+
    `<div data-taskbar-styles ${p.styles&&p.transparentTaskbar?'':'hidden'}>${p.styles?styleEditor(p.styles,busy):''}</div>`+
    settingsGroup(row(t('自动隐藏任务栏','Automatically hide taskbar'),'autoHide',p.autoHideTaskbar)+
      `<div class="setting-row" data-taskbar-hide-behavior ${p.autoHideTaskbar?'':'hidden'}><label>${t('隐藏行为','Hiding behavior')}</label>${settingsSelect('taskbar-hide-behavior',t('隐藏行为','Hiding behavior'),p.hideBehavior,hideBehaviorOptions(),busy || !p.autoHideTaskbar)}</div>`)+
    `${settingsReset('taskbar-reset',busy)}`:
    `<p>${t('使用分场景样式前，请先退出独立运行的 TranslucentTB。开启后，窗口最大化和前台应用全屏时默认使用亚克力。','Exit the standalone TranslucentTB app before enabling profiles. Maximized and full-screen windows use acrylic by default.')}</p>
     <p>${t('全屏样式会同时应用到各屏幕上的普通窗口和最大化窗口。Windows 在全屏时隐藏的任务栏会保持隐藏。','The full-screen profile also applies to visible and maximized windows on other monitors. Taskbars hidden by Windows stay hidden.')}</p>`+
    `<p>${t('自动隐藏：鼠标移到任务栏所在的屏幕边缘时显示。完全隐藏：鼠标移到边缘也不显示任务栏。','Auto-hide reveals the taskbar when the pointer reaches its screen edge. Completely hidden keeps it hidden at the edge as well.')}</p><p>${t('关闭此功能或退出 Lume 时，会恢复此功能修改前的任务栏设置；若恢复未完成，页面会显示实际错误。','Disabling the feature or exiting Lume restores the previous taskbar settings. Incomplete recovery is reported on this page.')}</p><p>${t('恢复默认会开启任务栏透明化、关闭自动隐藏，隐藏行为恢复为自动隐藏，并保留当前功能启用状态。','Restoring defaults turns transparency on and auto-hide off, resets hiding behavior to auto-hide, and keeps the current feature enable state.')}</p>`;
  return settingsFrame({title:t('任务栏美化','Taskbar appearance'),description:t('设置任务栏的透明效果、分场景样式和隐藏方式。','Customize taskbar transparency, profiles and hiding behavior.'),
    tab,body,scope:'taskbar',status:taskbarStatus(state),error:state.taskbarStatus==='error',backLabel:t('返回桌面美化','Back to desktop styles')});
}
const hideBehaviorOptions=()=>[['fully-hidden',t('完全隐藏','Completely hidden')],['auto-hide',t('自动隐藏','Auto-hide')]];
export function syncTaskbarControls(root,state) {
  const busy=['saving','loading'].includes(state.taskbarStatus),p=taskbarDisplayedPreferences(state);
  for(const [action,value] of [['toggle',p.enabled],['transparent',p.transparentTaskbar],['autoHide',p.autoHideTaskbar]]) {
    root.querySelectorAll(`[data-action="taskbar-${action}"]`).forEach(button=>{
      button.classList.toggle('checked',value);button.setAttribute('aria-checked',String(value));
      button.setAttribute('aria-busy',String(state.taskbarStatus==='saving'));
      syncSettingsControlBusy(button,busy);
    });
  }
  syncStyleEditor(root,p,busy);
  const behaviorRow=root.querySelector('[data-taskbar-hide-behavior]');
  if(behaviorRow) {
    behaviorRow.hidden=!p.autoHideTaskbar;
    syncSettingsSelect(root,'taskbar-hide-behavior',p.hideBehavior,hideBehaviorOptions(),busy || !p.autoHideTaskbar,true);
  }
  const reset=root.querySelector('[data-action="taskbar-reset"]');if(reset)syncSettingsControlBusy(reset,busy);
  const status=root.querySelector('[data-settings-scope="taskbar"] .status');
  if(status) {
    status.textContent=taskbarStatus(state);status.hidden=!status.textContent;
    status.setAttribute('role',state.taskbarStatus==='error'?'alert':'status');
    status.classList.toggle('error',state.taskbarStatus==='error');
  }
}
