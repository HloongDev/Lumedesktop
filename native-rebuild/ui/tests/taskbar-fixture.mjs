import {taskbarScenes} from '../system-feature-state.js';

export function taskbarSnapshot(){
  const styles={enabled:false};
  for(const scene of taskbarScenes){
    const acrylic=scene==='fullscreen'||scene==='maximized';
    styles[scene]={accent:acrylic?'acrylic':scene==='desktop'?'clear':'inherit',color:acrylic?'#202020':'#000000',
      opacity:acrylic?50:0,blurRadius:9,showPeek:false,showLine:false};
  }
  return {version:1,type:'taskbar-state',enabled:true,running:true,transparentTaskbar:true,autoHideTaskbar:false,
    hideBehavior:'auto-hide',applying:false,pendingRecovery:false,taskbars:1,mode:'windows11-x64',
    error:'',loadStatus:'loaded',revision:1,effectStatus:'applied',styles};
}
