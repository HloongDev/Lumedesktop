const channels=['auto','island','popup','tray'];
const validId=id=>typeof id==='string' && /^[A-Za-z0-9_.-]{1,64}$/.test(id);
const text=(value,max)=>typeof value==='string' && /[^ ]/.test(value) && value.length<=max && !/[\x00-\x1f]/.test(value);
const keys=(record,fields)=>record && typeof record==='object' && !Array.isArray(record) &&
  Object.keys(record).length===fields.length && fields.every(key=>Object.hasOwn(record,key));

export function validAgentCommand(action,fields) {
  if(action==='snapshot'||action==='copyPrompt')return keys(fields,[]);
  if(action==='configure')return keys(fields,['paused','defaultChannel']) &&
    typeof fields.paused==='boolean' && channels.includes(fields.defaultChannel);
  if(action==='cancel')return keys(fields,['id']) && validId(fields.id);
  if(action!=='add'||!keys(fields,['message','mode','when','count']))return false;
  const {message,mode,when,count}=fields;
  return text(message,255) && ['after','at','every'].includes(mode) && typeof when==='string' &&
    (mode==='at'?/^([01]\d|2[0-3]):[0-5]\d$/.test(when):/^[1-9]\d{0,6}m$/.test(when)) &&
    (count===''||mode==='every'&&typeof count==='string'&&/^[1-9]\d{0,6}$/.test(count)&&Number(count)<=1000000);
}

export function validAgentState(m) {
  return keys(m,['version','type','action','paused','defaultChannel','jobs','error']) &&
    m.version===1 && m.type==='agent-reminders-state' &&
    ['snapshot','copyPrompt','configure','add','cancel'].includes(m.action) &&
    typeof m.error==='string' && typeof m.paused==='boolean' && channels.includes(m.defaultChannel) &&
    Array.isArray(m.jobs) && m.jobs.length<=128 && m.jobs.every(job=>
      keys(job,['id','title','message','nextAt','channel','intervalMs','remaining']) &&
      validId(job.id) && text(job.title,63) && text(job.message,255) && channels.includes(job.channel) &&
      Number.isSafeInteger(job.nextAt) && job.nextAt>0 && job.nextAt<=253402300799999 &&
      Number.isSafeInteger(job.intervalMs) && (job.intervalMs===0||job.intervalMs>=10000&&job.intervalMs<=315360000000) &&
      Number.isInteger(job.remaining) && job.remaining>=0 && job.remaining<=1000000 &&
      (job.intervalMs!==0||job.remaining===1));
}
