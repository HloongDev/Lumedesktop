const storageKey = 'lume.manager-update-reminder.last-open-day';

function localDay() {
  const date = new Date();
  return date.getFullYear() * 10000 + (date.getMonth() + 1) * 100 + date.getDate();
}

function browserStorage() {
  try { return globalThis.localStorage; } catch { return null; }
}

export function createDailyUpdateReminder(show, storage = browserStorage(), today = localDay) {
  let openedDay = 0;
  let waiting = false;
  let snapshot;

  function tryShow() {
    if (!waiting || openedDay !== today() || !snapshot || snapshot.busy) return;
    const {update, enabled} = snapshot;
    if (update.status === 'idle' || update.status === 'checking') return;
    const newer = ['available', 'incompatible'].includes(update.status) && update.version;
    if (!enabled || !newer || show(update)) waiting = false;
  }

  return {
    open() {
      if (openedDay) return;
      openedDay = today();
      try {
        if (storage?.getItem(storageKey) === String(openedDay)) return;
        storage?.setItem(storageKey, String(openedDay));
      } catch { /* A blocked profile still allows one check in this window. */ }
      waiting = true;
      tryShow();
    },
    observe(update, busy, enabled) {
      snapshot = {update, busy, enabled};
      tryShow();
    },
    tryShow,
  };
}
