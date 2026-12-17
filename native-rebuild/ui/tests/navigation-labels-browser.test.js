import test from 'node:test';
import assert from 'node:assert/strict';
import path from 'node:path';
import {fileURLToPath} from 'node:url';
import {createBrowserHarness} from './component-settings-browser.mjs';

function installHost({language}) {
  const listeners = new Set();
  const settings = {version: 1, type: 'app-settings-state', revision: 1, language,
    performanceSettings: {fullscreenBehavior: 'pause', focusBehavior: 'ignore', batteryBehavior: 'ignore',
      powerSaverBehavior: 'ignore', remoteDesktopBehavior: 'pause', restartAfterLockScreen: false,
      displayPausePolicy: 'per-display', algorithm: 'grid'},
    autostart: false, busy: false, error: '', update: {status: 'idle', version: '', progress: 0}};
  const receive = message => listeners.forEach(listener => listener({data: message}));
  window.chrome = {webview: {
    addEventListener(type, listener) { if (type === 'message') listeners.add(listener); },
    removeEventListener(type, listener) { if (type === 'message') listeners.delete(listener); },
    postMessage(command) {
      if (command === 'v1|ready') queueMicrotask(() => {
        receive(settings);
        receive({version: 1, type: 'wallpaper-state', revision: 1, status: 'idle', error: '', loadStatus: 'fresh',
          playerAvailable: true, catalogStatus: 'ready', catalogError: '', likedIds: [], catalog: [], library: [],
          displays: [], download: {id: '', status: 'idle', received: 0, total: 0, error: ''}, pauseFullscreen: false});
      });
      else if (command?.scope === 'app-settings' && command.action === 'snapshot') queueMicrotask(() => receive(settings));
    },
  }};
}

function boxes(group) {
  const box = element => {
    const rect = element.getBoundingClientRect();
    return {left: rect.left, right: rect.right, top: rect.top, bottom: rect.bottom, width: rect.width, height: rect.height};
  };
  const toolbar = group.closest('.ModuleToolbar');
  const active = group.querySelector('.module-tab.active');
  const indicator = group.querySelector('[data-lume-motion-indicator]');
  return {toolbar: box(toolbar), group: box(group), left: box(toolbar.querySelector('.toolbar-side.left')),
    right: box(toolbar.querySelector('.toolbar-side.right')), active: box(active), indicator: box(indicator),
    tabs: [...group.querySelectorAll('.module-tab')].map(button => {
      const range = document.createRange();
      range.selectNodeContents(button);
      const text = range.getBoundingClientRect();
      return {label: button.textContent, button: box(button),
        text: {left: text.left, right: text.right, top: text.top, bottom: text.bottom},
        scrollWidth: button.scrollWidth, clientWidth: button.clientWidth};
    })};
}

function assertNavigationFits(label, geometry) {
  for (const tab of geometry.tabs) {
    assert.ok(tab.text.left >= tab.button.left - 0.5,
      `${label}: "${tab.label}" label starts inside its pill (${tab.text.left} < ${tab.button.left})`);
    assert.ok(tab.text.right <= tab.button.right + 0.5,
      `${label}: "${tab.label}" label ends inside its pill (${tab.text.right} > ${tab.button.right})`);
    assert.ok(tab.scrollWidth <= tab.clientWidth,
      `${label}: "${tab.label}" must not overflow its pill (${tab.scrollWidth} > ${tab.clientWidth})`);
  }
  assert.ok(Math.abs(geometry.indicator.left - geometry.active.left) < 1, `${label}: highlight left edge matches active tab`);
  assert.ok(Math.abs(geometry.indicator.right - geometry.active.right) < 1, `${label}: highlight right edge matches active tab`);
  assert.ok(Math.abs(geometry.indicator.top - geometry.active.top) < 1, `${label}: highlight top edge matches active tab`);
  assert.ok(Math.abs(geometry.indicator.bottom - geometry.active.bottom) < 1, `${label}: highlight bottom edge matches active tab`);
  assert.ok(geometry.left.right <= geometry.group.left + 0.5, `${label}: toolbar filter stays clear of navigation`);
  assert.ok(geometry.right.left >= geometry.group.right - 0.5, `${label}: search stays clear of navigation`);
  assert.ok(geometry.group.left >= geometry.toolbar.left - 0.5 && geometry.group.right <= geometry.toolbar.right + 0.5,
    `${label}: navigation stays inside the toolbar`);
}

test('module navigation labels fit their pills and the moving highlight in both languages', {
  skip: process.env.LUME_UI_BROWSER_TESTS !== '1', timeout: 90000,
}, async () => {
  const output = process.env.LUME_NAV_LABELS_BROWSER_OUTPUT ||
    fileURLToPath(new URL('../../../build-artifacts/navigation-labels-browser-20261217/', import.meta.url));
  const harness = await createBrowserHarness(output);
  try {
    for (const {width, height, language, theme} of [
      {width: 1536, height: 864, language: 'zh-CN'},
      {width: 1536, height: 864, language: 'en'},
      {width: 960, height: 540, language: 'en'},
      {width: 680, height: 864, language: 'zh-CN'},
      {width: 680, height: 864, language: 'en'},
      {width: 1536, height: 864, language: 'en', theme: 'light-blue'},
    ]) {
      const label = `${width}x${height} ${language}${theme ? ` ${theme}` : ''}`;
      const page = await harness.browser.newPage({viewport: {width, height}, reducedMotion: 'no-preference'});
      try {
        const errors = [];
        page.on('pageerror', error => errors.push(error.message));
        await page.addInitScript(installHost, {language});
        await page.goto(harness.origin);
        const homeLabel = language === 'en' ? 'Home' : '首页';
        const officialLabel = language === 'en' ? 'Official wallpapers' : '官方壁纸';
        await page.waitForFunction(expected => document.querySelector('.module-tab[data-view="home"]')?.textContent === expected,
          homeLabel);
        await page.locator('.HomeModuleTabs[data-lume-motion-group]').waitFor();
        if (theme) {
          await page.evaluate(theme => {
            document.documentElement.dataset.uiTheme = theme;
            window.dispatchEvent(new Event('resize'));
          }, theme);
        }
        assertNavigationFits(`${label} home`, await page.locator('.HomeModuleTabs').evaluate(boxes));
        await page.locator('.module-tab[data-view="wallpaperOfficial"]').click();
        await page.waitForFunction(expected =>
          document.querySelector('.module-tab[data-view="wallpaperOfficial"]')?.textContent === expected &&
          document.querySelector('.module-tab[data-view="wallpaperOfficial"]')?.classList.contains('active'), officialLabel);
        await page.locator('.HomeModuleTabs').evaluate(async group => {
          await new Promise(requestAnimationFrame);
          group.querySelector('[data-lume-motion-indicator]')?.getAnimations().forEach(animation => animation.finish());
          await new Promise(requestAnimationFrame);
        });
        const geometry = await page.locator('.HomeModuleTabs').evaluate(boxes);
        assertNavigationFits(`${label} official`, geometry);
        assert.deepEqual(errors, [], `${label}: no page errors`);
      } finally {
        await page.close();
      }
    }
  } finally {
    await harness.close();
  }
});
