import {toggle} from './dom.js';
import {settingsFrame,settingsGroup,settingsSelect,syncSettingsSelect,syncSettingsControlBusy,settingsReset} from './settings-frame.js';
import {settingsRange,syncSettingsRange} from './settings-range.js';
import {t} from './localization.js';

const sides=()=>[['left',t('屏幕左侧','Left edge')],['right',t('屏幕右侧','Right edge')]];
const groupings=()=>[['app',t('按应用分组','Group by app')],['window',t('单窗口独立卡片','One card per window')]];
const busy=state=>['loading','saving'].includes(state.stageManagerStatus);

export const stageManagerDefaults=()=>({
  enabled:false,
  running:false,
  visible:false,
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
  groupCount:0,
});

export function validStageManagerState(message) {
  const keys=[
    'version','type','enabled','running','visible','side','stripWidth','maxCards',
    'grouping','minimizeInactive','autoHideOnOverlap','livePreview','livePreviewStatus',
    'screen','screenCount','groupCount','loadStatus','error','result','saved',
  ];
  return !!message&&typeof message==='object'&&!Array.isArray(message)&&
    keys.every(key=>Object.hasOwn(message,key))&&Object.keys(message).every(key=>keys.includes(key))&&
    message.version===1&&message.type==='stage-manager-state'&&
    ['enabled','running','visible','minimizeInactive','autoHideOnOverlap','livePreview','saved'].every(key=>typeof message[key]==='boolean')&&
    ['left','right'].includes(message.side)&&
    Number.isSafeInteger(message.stripWidth)&&message.stripWidth>=140&&message.stripWidth<=320&&
    Number.isSafeInteger(message.maxCards)&&message.maxCards>=3&&message.maxCards<=8&&
    ['app','window'].includes(message.grouping)&&
    ['off','active','paused-hidden','permission-required','unsupported'].includes(message.livePreviewStatus)&&
    Number.isSafeInteger(message.screen)&&message.screen>=0&&message.screen<=64&&
    Number.isSafeInteger(message.screenCount)&&message.screenCount>=1&&message.screenCount<=64&&
    Number.isSafeInteger(message.groupCount)&&message.groupCount>=0&&message.groupCount<=1024&&
    ['fresh','loaded','recovered','failed'].includes(message.loadStatus)&&
    ['','runtime','save','rollback'].includes(message.error)&&
    ['snapshot','applied'].includes(message.result)&&
    (!message.saved||(message.result==='applied'&&message.error===''&&message.loadStatus==='loaded'));
}

export function stageManagerStatus(state) {
  if(state.stageManagerStatus==='loading')return t('正在读取台前调度设置...','Loading Stage Manager settings...');
  if(state.stageManagerStatus==='saving')return '';
  if(state.stageManagerStatus==='unavailable')return t('桌面宿主未连接，台前调度设置未保存','Desktop host disconnected. Stage Manager settings were not saved.');
  if(state.stageManagerStatus==='error')return {
    runtime:t('台前调度启动失败，请检查桌面权限或重试','Could not start Stage Manager. Check desktop permissions and try again.'),
    save:t('台前调度设置保存失败，请重试','Could not save Stage Manager settings. Please try again.'),
    rollback:t('台前调度恢复失败，请重新启用','Could not restore Stage Manager. Enable it again.'),
  }[state.stageManagerError]||t('台前调度配置读取失败，当前使用默认设置；尚未保存','Could not load Stage Manager settings. Using defaults; not yet saved.');
  if(state.stageManagerLoadStatus==='recovered')return t('已从备份恢复台前调度配置，尚未保存到主配置','Stage Manager settings restored from backup; not yet saved to the main configuration.');
  if(state.stageManager.livePreview&&state.stageManager.livePreviewStatus==='permission-required')
    return t('实时动态预览需要 Windows 11 无边框捕获权限，当前已自动回退为节能快照','Live preview needs Windows 11 borderless capture permission; using lightweight snapshots for now.');
  if(state.stageManager.livePreview&&state.stageManager.livePreviewStatus==='unsupported')
    return t('当前系统不支持 Windows 11 无边框实时捕获，已自动回退为节能快照','Windows 11 borderless capture is unavailable on this system; using lightweight snapshots.');
  return '';
}

export function stageManagerNotice(state,{previousStatus,hasInlineStatus=false}={}) {
  if(hasInlineStatus)return null;
  if(['error','unavailable','recovered'].includes(state.stageManagerStatus))return stageManagerStatus(state);
  if(state.stageManagerStatus==='saved'&&previousStatus==='saving')return t('台前调度设置已应用并保存','Stage Manager settings applied and saved');
  return null;
}

export function stageManagerPage(state,tab='settings') {
  const p=state.stageManager,disabled=busy(state);
  const title=t('台前调度','Stage Manager');
  const description=t('在屏幕侧边悬浮展示 3D 透视窗口卡片，悬停放大、一键切换工作组。','Float 3D perspective window cards along the screen edge with hover magnification and one-click workspace switching.');
  const row=(label,control)=>`<div class="setting-row"><label>${label}</label>${control}</div>`;
  const toggleRow=(label,action,checked)=>row(label,toggle(checked,label,action,disabled));
  const body=tab==='settings'?
    settingsGroup(
      `<div class="setting-row"><label for="stageManager-side">${t('停靠位置','Screen edge')}</label>${settingsSelect('stageManager-side',t('停靠位置','Screen edge'),p.side,sides(),disabled)}</div>`+
      `<div class="setting-row"><label for="stageManager-grouping">${t('分组方式','Window grouping')}</label>${settingsSelect('stageManager-grouping',t('分组方式','Window grouping'),p.grouping,groupings(),disabled)}</div>`+
      `<div class="setting-row">${settingsRange('stageManager-width',t('卡片宽度','Card width'),p.stripWidth,140,320,' px',disabled,'stageManager','width')}</div>`+
      `<div class="setting-row">${settingsRange('stageManager-maxCards',t('最多显示卡片数','Visible cards'),p.maxCards,3,8,t(' 张',''),disabled,'stageManager','maxCards')}</div>`,
      t('布局与尺寸','Layout & size')
    )+
    settingsGroup(
      toggleRow(t('实时动态预览（GPU）','Live preview (GPU)'),'stageManager-livePreview',p.livePreview)+
      `<p class="setting-hint">${t('开启后未最小化的后台窗口将在侧边 3D 卡片中实时刷新（15–30fps），侧边栏自动隐藏时自动休眠以节省显存；建议搭配关闭下方“自动最小化”以持续观看视频或终端输出。','Streams live frames (15–30fps) for non-minimized background windows on GPU and pauses automatically when hidden. Disable auto-minimize below to keep background apps updating live.')}</p>`+
      toggleRow(t('切换时自动最小化其他窗口','Minimize inactive groups when switching'),'stageManager-minimizeInactive',p.minimizeInactive)+
      toggleRow(t('重叠窗口自动隐藏（鼠标贴边滑出）','Auto-hide when active window overlaps edge'),'stageManager-autoHideOnOverlap',p.autoHideOnOverlap),
      t('预览与交互','Preview & behavior')
    )+
    `${settingsReset('stageManager-reset',disabled)}`:
    `<div class="settings-details"><h3>${t('功能说明','About Stage Manager')}</h3>`+
    `<p>${t('在屏幕左侧或右侧以原生 macOS 3D 透视斜角悬浮展示其他窗口/应用组，卡片之外的空白区域与桌面图标完全可穿透点击，绝不打乱桌面图标布局。','Floats 3D perspective window cards along the screen edge with full click-through outside the cards so desktop icons stay untouched.')}</p>`+
    `<p>${t('支持鼠标悬停弹簧放大、多窗口 3D 叠牌展开、滚轮翻页、右键关闭窗口或忽略指定应用；当活动窗口最大化或覆盖边缘时可自动收起，鼠标贴边即刻滑出；关闭或退出 Lume 时自动恢复被最小化的窗口。','Supports spring hover magnification, fanned multi-window stacks, scroll paging, right-click window closing or app exclusion, overlap auto-hide with edge reveal, and automatic window restoration on exit.')}</p></div>`;
  return settingsFrame({
    title,description,tab,body,
    status:stageManagerStatus(state),
    error:state.stageManagerStatus==='error',
    scope:'stageManager',
    backLabel:t('返回桌面美化','Back to desktop styles'),
  });
}

export function syncStageManagerControls(root,state) {
  const disabled=busy(state),p=state.stageManager;
  root.querySelectorAll('[data-action="stageManager-toggle"]').forEach(button=>{
    button.classList.toggle('checked',p.enabled);
    button.setAttribute('aria-checked',String(p.enabled));
    syncSettingsControlBusy(button,disabled);
  });
  for(const [action,value] of [
    ['stageManager-livePreview',p.livePreview],
    ['stageManager-minimizeInactive',p.minimizeInactive],
    ['stageManager-autoHideOnOverlap',p.autoHideOnOverlap],
  ]) {
    root.querySelectorAll(`[data-action="${action}"]`).forEach(button=>{
      button.classList.toggle('checked',value);
      button.setAttribute('aria-checked',String(value));
      syncSettingsControlBusy(button,disabled);
    });
  }
  syncSettingsSelect(root,'stageManager-side',p.side,sides(),disabled,true);
  syncSettingsSelect(root,'stageManager-grouping',p.grouping,groupings(),disabled,true);
  syncSettingsRange(root,'stageManager-width',p.stripWidth,140,320,' px',disabled);
  syncSettingsRange(root,'stageManager-maxCards',p.maxCards,3,8,t(' 张',''),disabled);
  const reset=root.querySelector('[data-action="stageManager-reset"]');if(reset)syncSettingsControlBusy(reset,disabled);
  const status=root.querySelector('[data-settings-scope="stageManager"] .status');
  if(status) {
    status.textContent=stageManagerStatus(state);status.hidden=!status.textContent;
    status.setAttribute('role',state.stageManagerStatus==='error'?'alert':'status');
    status.classList.toggle('error',state.stageManagerStatus==='error');
  }
}
