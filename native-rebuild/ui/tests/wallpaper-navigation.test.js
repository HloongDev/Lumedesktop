import test from "node:test";
import assert from "node:assert/strict";
import {createWallpaperScrollMemory} from "../wallpaper-navigation.js";
import {initialState,reduce} from "../state.js";
import {catalog,search} from "../pages.js";

test("turning off wallpapers clears stale navigation and keeps desktop search available",()=>{
  let state=initialState();
  assert.equal(state.view,"home");
  for(const view of ["wallpaperLocal","wallpaperDetail","applicationSettings"])
    state=reduce(state,{type:"navigate",view});
  state.wallpaper.library=[{id:"example",title:"Example wallpaper"}];
  state=reduce(state,{type:"wallpaper-enabled",enabled:false});
  assert.equal(state.view,"applicationSettings");
  assert.deepEqual(state.wallpaper.library,[]);
  state=reduce(state,{type:"back"});
  assert.equal(state.view,initialState(false).view);
  assert.equal(state.view,"desktopBeauty");
  assert.doesNotMatch(catalog(state,false),/data-view="wallpaper/);
  assert.match(catalog(state,false),/SearchInput/);
  assert.doesNotMatch(search({...state,query:"Example"}),/Example wallpaper/);
  for(const view of ["home","wallpaperOfficial","wallpaperLocal","wallpaperDetail"])
    assert.equal(reduce(state,{type:"navigate",view}),state);
  state=reduce(state,{type:"wallpaper-enabled",enabled:true});
  assert.match(catalog(state,false),/data-view="wallpaperLocal"/);
  assert.equal(reduce(state,{type:"navigate",view:"home"}).view,"home");
});

function fixture() {
  const grid={scrollTop:0};
  return {grid,querySelector:selector=>selector===".wallpaper-grid"?grid:null};
}
test("returning from detail restores each wallpaper list independently",()=>{
  const memory=createWallpaperScrollMemory(),root=fixture(),state=initialState();
  state.view="wallpaperOfficial";
  state.wallpaperBrowse.official.page=3;
  memory.restore(root,state);
  root.grid.scrollTop=1250;
  memory.capture(root);
  memory.restore(root,{...state,view:"wallpaperDetail"});
  memory.restore(root,{...state,view:"wallpaperLocal"});
  assert.equal(root.grid.scrollTop,0);
  root.grid.scrollTop=400;
  memory.capture(root);
  memory.restore(root,state);
  assert.equal(root.grid.scrollTop,1250);
  memory.restore(root,{...state,view:"wallpaperLocal"});
  assert.equal(root.grid.scrollTop,400);
});
test("pagination and filtering reset scroll without reusing a stale list position",()=>{
  const memory=createWallpaperScrollMemory(),root=fixture(),state=initialState();
  state.view="wallpaperOfficial";
  memory.restore(root,state);
  root.grid.scrollTop=900;
  memory.capture(root);
  state.wallpaperBrowse.official={kind:"image",query:"",page:1};
  memory.restore(root,state);
  assert.equal(root.grid.scrollTop,0);
  root.grid.scrollTop=300;
  memory.capture(root);
  memory.reset();
  memory.capture(root);
  memory.restore(root,state);
  assert.equal(root.grid.scrollTop,0);
});
test("search results retain their own page position and a new query starts at the top",()=>{
  const memory=createWallpaperScrollMemory(),root=fixture();
  const state={...initialState(),view:"search",query:"forest",wallpaperSearchPage:2};
  memory.restore(root,state);
  root.grid.scrollTop=640;
  memory.capture(root);
  memory.restore(root,{...state,view:"wallpaperDetail"});
  memory.restore(root,state);
  assert.equal(root.grid.scrollTop,640);
  memory.restore(root,{...state,query:"space",wallpaperSearchPage:1});
  assert.equal(root.grid.scrollTop,0);
});
