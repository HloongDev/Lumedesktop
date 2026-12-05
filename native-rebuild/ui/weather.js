import {escapeHTML as h} from './dom.js';
import {settingsFrame,settingsSelect,syncSettingsSelect,settingsReset} from './settings-frame.js';
import {glassSettingsSection} from './glass-settings.js';
import {t} from './localization.js';

export const weatherStyles=()=>[['1',t('样式一','Style 1')],['2',t('样式二','Style 2')],['3',t('样式三','Style 3')],['4',t('样式四','Style 4')]];
const materials=()=>[['liquid-glass',t('液态玻璃','Liquid glass')],['frosted-glass',t('磨砂玻璃','Frosted glass')],['none',t('无材质','No material')]];
export const weatherCities=[['auto','自动定位'],['beijing','北京'],['shanghai','上海'],['guangzhou','广州'],
  ['shenzhen','深圳'],['hangzhou','杭州'],['chengdu','成都'],['wuhan','武汉'],['nanjing','南京']];
const locationFailed=state=>state.weather.enabled&&state.weather.city==='auto'&&state.weatherData.error==='location';
const locationButton=(action,label,hidden=false,disabled=false)=>
  `<button type="button" class="settings-reset-button clock-position-button" data-action="${action}" ${hidden?'hidden':''} ${disabled?'disabled':''}>${h(label)}</button>`;
export function weatherStatus(state) {
  if(state.weatherStatus==='saving')return '';
  if(state.weatherStatus==='loading')return t('正在读取设置...','Loading settings...');
  if(state.weatherStatus==='unavailable')return t('桌面宿主未连接，天气设置未保存','Desktop host disconnected. Weather settings were not saved.');
  if(state.weatherStatus==='error')return {
    runtime:t('天气组件启动失败，请检查安装文件','Could not start the weather widget. Check the installation files.'),
    layer:t('无法把天气组件放到桌面层，可能有更高权限的覆盖窗口；请关闭后重试','Could not place the weather widget on the desktop layer. A higher-privilege overlay may block it; close it and try again.'),
    save:t('天气设置保存失败，已恢复此前设置，请重试','Could not save weather settings. Previous settings restored. Please try again.'),
    rollback:t('天气组件恢复失败，请重新启用组件','Could not restore the weather widget. Enable it again.'),
  }[state.weatherError] || t('天气配置读取失败，当前使用默认设置；尚未保存','Could not load weather settings. Using defaults; not yet saved.');
  if(state.weatherLoadStatus==='recovered')return t('已从备份恢复天气配置，尚未保存到主配置','Weather settings restored from backup; not yet saved to the main configuration.');
  if(!state.weather.enabled)return '';
  if(state.weatherData.loading)return t('正在获取天气...','Fetching weather...');
  if(locationFailed(state))return state.weatherData.systemLocation==='off'?
    t('自动定位失败。可开启 Windows 定位后重试。','Automatic location failed. Turn on Windows location and try again.'):
    t('暂时无法自动定位，请重试。','Automatic location is temporarily unavailable. Try again.');
  if(state.weatherData.error)return state.weatherData.hasWeather?t('天气更新失败，显示上次天气','Weather update failed. Showing the last available weather.'):t('天气暂不可用，请稍后刷新','Weather is temporarily unavailable. Refresh later.');
  if(state.weatherData.cacheWriteFailed)return t('天气已更新，本地缓存保存失败','Weather updated, but the local cache could not be saved.');
  if(state.weatherMaterialStatus==='transparent-fallback')return t('当前使用兼容材质','Using a compatible material.');
  return '';
}
export function weatherNotice(state,{previousStatus,hasInlineStatus=false}={}) {
  if(hasInlineStatus)return null;
  if(['error','unavailable','recovered'].includes(state.weatherStatus))return weatherStatus(state);
  if(state.weatherStatus==='saved'&&previousStatus==='saving')return t('天气设置已应用并保存','Weather settings applied and saved');
  return null;
}
export function weatherPage(state,tab='settings') {
  const description=t('在桌面显示当前天气。','Display current weather on your desktop.');
  const disabled=state.weatherStatus==='saving',p=state.weather;
  const failed=locationFailed(state);
  const body=tab==='settings'?
    `<div class="setting-row" data-weather-location-recovery ${failed?'':'hidden'}><label>${t('自动定位','Automatic location')}</label><div class="clock-position">${locationButton('weather-location-settings',t('打开定位设置','Open location settings'),state.weatherData.systemLocation!=='off')}${locationButton('weather-location-retry',t('重试定位','Retry location'),false,disabled||state.weatherData.loading)}</div></div>`+
    `<div class="setting-row"><label for="weather-style">${t('样式','Style')}</label>${settingsSelect('weather-style',t('样式','Style'),p.style||'1',weatherStyles(),disabled)}</div>`+
    `<div class="setting-row"><label for="weather-material">${t('材质设置','Material')}</label>${settingsSelect('weather-material',t('材质设置','Material'),p.material,materials(),disabled)}</div>`+
    glassSettingsSection('weather')+
    `${settingsReset('weather-reset',disabled)}`:
    `<div class="settings-details"><h3>${t('功能说明','About this widget')}</h3><p>${h(description)}</p><p>${t('组件可拖动、调整大小或锁定，位置随拖动保存。右键菜单或 F5 可刷新天气。退出 Lume 时组件一同关闭。','Drag, resize or lock the widget. Its position is saved when dragged. Refresh weather with the context menu or F5. The widget closes when you exit Lume.')}</p>`+
    `</div>`;
  return settingsFrame({title:t('天气','Weather'),description,tab,body,status:weatherStatus(state),error:state.weatherStatus==='error',scope:'weather'});
}
export function syncWeatherControls(root,state) {
  const disabled=state.weatherStatus==='saving';
  root.querySelectorAll('[data-action="weather-toggle"]').forEach(button=>{
    button.classList.toggle('checked',state.weather.enabled);
    button.setAttribute('aria-checked',String(state.weather.enabled));button.disabled=disabled;
  });
  syncSettingsSelect(root,'weather-style',state.weather.style||'1',weatherStyles(),disabled);
  syncSettingsSelect(root,'weather-material',state.weather.material,materials(),disabled);
  const recovery=root.querySelector('[data-weather-location-recovery]');
  if(recovery) {
    recovery.hidden=!locationFailed(state);
    const settings=recovery.querySelector('[data-action="weather-location-settings"]');
    if(settings)settings.hidden=state.weatherData.systemLocation!=='off';
    const retry=recovery.querySelector('[data-action="weather-location-retry"]');
    if(retry)retry.disabled=disabled||state.weatherData.loading;
  }
  const reset=root.querySelector('[data-action="weather-reset"]');if(reset)reset.disabled=disabled;
  const status=root.querySelector('[data-settings-scope="weather"] .status');
  if(status) {
    status.textContent=weatherStatus(state);status.hidden=!status.textContent;
    status.setAttribute('role',state.weatherStatus==='error'?'alert':'status');
    status.classList.toggle('error',state.weatherStatus==='error');
  }
}
