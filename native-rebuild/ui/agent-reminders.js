import {escapeHTML as h,toggle} from './dom.js';
import {getLanguage,t} from './localization.js';
import {settingsGroup} from './settings-frame.js';

const channelLabels=()=>({
  auto:t('自动','Automatic'),island:t('灵动岛','Dynamic Island'),
  popup:t('独立弹窗','Pop-up'),tray:t('系统托盘','System tray'),
});

export function agentRemindersPage() {
  const channel=t('默认提醒方式','Default delivery');
  const enabled=t('启用提醒','Deliver reminders');
  const options=Object.entries(channelLabels()).map(([key,label])=>`<option value="${key}">${label}</option>`).join('');
  const intro=`<div class="agent-row">
      <div><h2>${t('连接你的 Agent','Connect your agent')}</h2>
        <p>${t('将提示词粘贴给能运行本机命令的 Agent，然后试试“20 分钟后提醒我休息”。','Paste the prompt into an agent that can run local commands. Try “Remind me to take a break in 20 minutes.”')}</p></div>
      <button class="agent-button agent-button--primary" data-agent="copyPrompt" disabled>
        <svg viewBox="0 0 20 20" width="16" height="16" aria-hidden="true"><rect x="7" y="7" width="10" height="11" rx="2"/><path d="M13 5V4a2 2 0 0 0-2-2H5a2 2 0 0 0-2 2v7a2 2 0 0 0 2 2"/></svg>${t('复制配置提示词','Copy setup prompt')}
      </button>
    </div>
    <div class="agent-row">
      <div><strong>${enabled}</strong>
        <p data-agent-hint></p></div>${toggle(true,enabled,'agent-toggle',true,true)}
    </div>
    <div class="agent-row">
      <div><strong>${channel}</strong><p data-agent-channel-hint></p></div>
      <select data-agent-channel aria-label="${channel}" disabled>${options}</select>
    </div>`;
  return `<section class="agent-reminders" data-agent-reminders>
    <h1 class="settings-component-title">${t('Agent 提醒','Agent reminders')}</h1>
    ${settingsGroup(intro)}
    <div class="agent-heading">
      <h2>${t('已有定时任务','Scheduled reminders')} <span data-agent-count></span></h2>
      <button class="agent-button" data-agent="new" aria-expanded="false" aria-controls="agent-form" disabled>${t('＋ 新建提醒','＋ New reminder')}</button>
    </div>
    ${settingsGroup(reminderForm()+'<ul data-agent-jobs></ul>')}
    <div class="agent-feedback" role="status">
      <span data-agent-status>${t('正在读取提醒…','Loading reminders…')}</span>
      <button class="agent-button" data-agent="snapshot" hidden>${t('重试','Retry')}</button>
    </div>
  </section>`;
}

function reminderForm() {
  return `<form id="agent-form" hidden>
    <input name="message" type="text" required maxlength="255" autocomplete="off"
      aria-label="${t('提醒内容','Message')}" placeholder="${t('要提醒你做什么？','What should you be reminded of?')}">
    <div class="agent-fields">
      <select name="mode" aria-label="${t('时间类型','Schedule')}">
        <option value="after">${t('延时提醒','After')}</option>
        <option value="at">${t('指定时刻','At time')}</option>
        <option value="every">${t('重复提醒','Repeat every')}</option>
      </select>
      <label data-agent-minutes><input type="number" name="minutes" required min="1" max="5256000" value="20">${t('分钟','min')}</label>
      <label data-agent-time hidden><input type="time" name="time" value="09:00" required aria-label="${t('下一个本地时刻','Next local time')}">${t('下一个该时刻','Next occurrence')}</label>
      <label data-agent-repeat hidden><input type="number" name="count" min="1" max="1000000" placeholder="${t('不限','∞')}">${t('次','times')}</label>
      <button type="submit" class="agent-button agent-button--primary">${t('添加','Add')}</button>
    </div>
  </form>`;
}

function frequency({intervalMs,remaining}) {
  if(!intervalMs)return t('一次','Once');
  const [unit,label]=[[86400000,t('天','d')],[3600000,t('小时','h')],[60000,t('分钟','min')],[1000,t('秒','s')]]
    .find(([unit])=>intervalMs%unit===0)??[1,'ms'];
  const interval=`${intervalMs/unit} ${label}`;
  return t(`每 ${interval}`,`Every ${interval}`)+(remaining?t(`，剩 ${remaining} 次`,`, ${remaining} left`):'');
}

function jobList(jobs,paused) {
  if(!jobs.length)return `<li class="agent-empty">${t('暂无定时任务。你可以新建提醒，或让 Agent 来安排。','No scheduled reminders. Add one here or ask your agent.')}</li>`;
  const format=new Intl.DateTimeFormat(getLanguage(),{dateStyle:'medium',timeStyle:'medium',hour12:false});
  const labels=channelLabels(),now=Date.now();
  const nextLabel=t('下次','Next');
  return [...jobs].sort((a,b)=>a.nextAt-b.nextAt).map(job=>{
    const due=paused?t('已暂停','Paused'):job.nextAt<=now?t('等待提醒','Pending'):nextLabel;
    return `<li class="agent-row" data-agent-id="${h(job.id)}">
      <div>
        <strong>${job.title==='Lume'?'':h(job.title)+' · '}${h(job.message)}</strong>
        <p>${due} ${format.format(job.nextAt)} · ${frequency(job)} · ${labels[job.channel]}</p>
        <small>ID  ${h(job.id)}</small>
      </div>
      <button class="agent-button" data-agent="cancel" aria-label="${h(t('取消任务 ','Cancel reminder ')+job.message)}">${t('取消任务','Cancel')}</button>
    </li>`;
  }).join('');
}

function feedback({action,error}) {
  if(error)return ({
    'copy-failed':t('复制失败，请确认安装目录中有 LumeNotify.exe 并重试。','Could not copy. Check that LumeNotify.exe is installed and retry.'),
    'load-failed':t('无法读取本地提醒文件，原文件已保留。','Could not read the local reminders file. It was left unchanged.'),
    'save-failed':t('保存失败，原有设置和任务已保留。','Save failed. Your previous settings and reminders were kept.'),
    'not-found':t('这条任务已结束或被取消。','This reminder has already ended or was cancelled.'),
    'queue-full':t('已有 128 条任务，请先取消一条。','There are already 128 reminders. Cancel one first.'),
  })[error]||t('请检查提醒内容和时间。','Check the message and schedule.');
  if(action==='copyPrompt')return t('提示词已复制，粘贴给 Agent 即可。','Setup prompt copied. Paste it into your agent.');
  if(action==='add')return t('已添加提醒','Reminder added');
  if(action==='cancel')return t('已取消任务','Reminder cancelled');
  return '';
}

export function mountAgentReminders(root,{send,showNotice,refreshChoices}) {
  let page=null,data=null,pending='',timer,refreshNeeded=false;
  const find=selector=>page.querySelector(selector);
  function busy(value) {
    for(const control of page.querySelectorAll('button:not(.settings-choice__trigger),select,input'))
      control.disabled=value;
    refreshChoices();
  }
  function unavailable() {
    pending='';
    busy(true);
    find('[data-agent-status]').textContent=t('暂时无法读取提醒，请重试。','Reminders are unavailable. Please retry.');
    const retry=find('[data-agent="snapshot"]');
    retry.hidden=retry.disabled=false;
  }
  function request(action,fields={}) {
    if(!page||(pending&&pending!=='snapshot'))return;
    // Live updates must not take focus from someone composing a reminder.
    clearTimeout(timer);
    pending=action;
    if(!data||action!=='snapshot')busy(true);
    timer=setTimeout(unavailable,5000);
    if(!send(action,fields)){clearTimeout(timer);unavailable();}
  }
  function formVisible(visible) {
    const form=find('form');
    form.hidden=!visible;
    const button=find('[data-agent="new"]');
    button.setAttribute('aria-expanded',String(visible));
    button.textContent=visible?t('收起','Close'):t('＋ 新建提醒','＋ New reminder');
    if(visible)form.elements.message.focus();
  }
  function syncMode() {
    const {mode,minutes,time,count}=find('form').elements;
    find('[data-agent-minutes]').hidden=minutes.disabled=mode.value==='at';
    find('[data-agent-time]').hidden=time.disabled=mode.value!=='at';
    find('[data-agent-repeat]').hidden=count.disabled=mode.value!=='every';
  }
  function bind() {
    const form=find('form');
    form.elements.mode.onchange=syncMode;
    form.onsubmit=event=>{
      event.preventDefault();
      const {mode,message,minutes,time,count}=form.elements;
      if(!message.value.trim()){message.focus();return;}
      request('add',{message:message.value.trim(),mode:mode.value,
        when:mode.value==='at'?time.value:Number(minutes.value)+'m',
        count:mode.value==='every'&&count.value?String(Number(count.value)):''});
    };
    find('[data-agent-channel]').onchange=event=>request('configure',{paused:data.paused,defaultChannel:event.target.value});
    find('[data-action="agent-toggle"]').onclick=()=>request('configure',{paused:!data.paused,defaultChannel:data.defaultChannel});
    page.onclick=event=>{
      const button=event.target.closest('[data-agent]');
      if(!button||button.disabled)return;
      const action=button.dataset.agent;
      if(action==='new')formVisible(form.hidden);
      else if(action==='cancel'){
        const label=button.getAttribute('aria-label');
        button.dataset.agent='confirm';
        button.textContent=t('确认取消','Confirm');
        button.setAttribute('aria-label',button.textContent);
        button.onblur=()=>{
          button.dataset.agent='cancel';
          button.textContent=t('取消任务','Cancel');
          button.setAttribute('aria-label',label);
        };
      }else if(action==='confirm')request('cancel',{id:button.closest('[data-agent-id]').dataset.agentId});
      else if(action==='copyPrompt'||action==='snapshot')request(action);
    };
  }
  function receive(message) {
    if(!page)return;
    if(message.type==='agent-reminders-changed'){
      if(pending)refreshNeeded=true;
      else request('snapshot');
      return;
    }
    if(message.action!==pending)return;
    clearTimeout(timer);
    pending='';
    data=message;
    const failed=data.error==='load-failed';
    const retry=find('[data-agent="snapshot"]');
    retry.hidden=!failed;
    busy(failed);
    retry.disabled=false;
    const toggle=find('[data-action="agent-toggle"]');
    toggle.classList.toggle('checked',!data.paused);
    toggle.setAttribute('aria-checked',String(!data.paused));
    find('[data-agent-hint]').textContent=data.paused?
      t('任务已保留，恢复后每条逾期任务只提醒一次。','Tasks are kept. Each overdue task will fire once when resumed.'):
      t('请保持 Lume 运行。暂停只影响本页任务。','Keep Lume running. Pausing only affects tasks on this page.');
    find('[data-agent-channel]').value=data.defaultChannel;
    find('[data-agent-channel-hint]').textContent=data.defaultChannel==='auto'?
      t('新任务优先用灵动岛，不可用时依次尝试弹窗和托盘。','New tasks try the island first, then a pop-up and the system tray.'):
      t('用于未指定方式的新任务。所选方式不可用时会延后提醒。','Only for new tasks without an explicit channel. Delivery waits if unavailable.');
    find('[data-agent-count]').textContent=failed?'':String(data.jobs.length);
    find('[data-agent-jobs]').innerHTML=failed?'':jobList(data.jobs,data.paused);
    if(!data.error&&data.action==='add'){find('form').reset();formVisible(false);}
    if(!failed)syncMode();
    refreshChoices();
    const notice=feedback(data);
    find('[data-agent-status]').textContent=failed?notice:'';
    if(!failed&&notice)showNotice(notice);
    if(refreshNeeded){refreshNeeded=false;request('snapshot');}
  }
  function setVisible(visible) {
    const next=visible?root.querySelector('[data-agent-reminders]'):null;
    if(next===page)return;
    clearTimeout(timer);
    pending='';refreshNeeded=false;data=null;
    page=next;
    if(page){bind();request('snapshot');}
  }
  return {setVisible,receive,dispose:()=>setVisible(false)};
}
