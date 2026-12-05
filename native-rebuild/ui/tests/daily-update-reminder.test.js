import test from 'node:test';
import assert from 'node:assert/strict';
import {createDailyUpdateReminder} from '../daily-update-reminder.js';

function fixture() {
  let day = 20261205;
  const shown = [];
  const values = new Map();
  const storage = {getItem: key => values.get(key), setItem: (key, value) => values.set(key, value)};
  const create = () => createDailyUpdateReminder(update => {
    shown.push(update.version);
    return true;
  }, storage, () => day);
  return {create, shown, nextDay: () => ++day};
}
const available = {status: 'available', version: '1.2.0'};

test('first manager open can wait for its update result, then stays silent until the next day', () => {
  const {create, shown, nextDay} = fixture();
  const first = create();
  first.open();
  first.observe({status: 'checking'}, true, true);
  assert.deepEqual(shown, []);
  first.observe(available, false, true);
  first.observe(available, false, true);
  const second = create();
  second.open();
  second.observe(available, false, true);
  assert.deepEqual(shown, ['1.2.0']);
  nextDay();
  const third = create();
  third.observe(available, false, true);
  assert.equal(shown.length, 1);
  third.open();
  assert.deepEqual(shown, ['1.2.0', '1.2.0']);
});

test('no update, a check failure or a disabled reminder stays silent on first open and later the same day', () => {
  for (const [result, enabled] of [[{status: 'current'}, true], [{status: 'error'}, true], [available, false]]) {
    const {create, shown} = fixture();
    const first = create();
    first.open();
    first.observe(result, false, enabled);
    first.observe(available, false, true);
    const second = create();
    second.open();
    second.observe(available, false, true);
    assert.deepEqual(shown, []);
  }
});

test('a manager left open overnight does not display a reminder from a later check', () => {
  const {create, shown, nextDay} = fixture();
  const first = create();
  first.open();
  nextDay();
  first.observe(available, false, true);
  assert.deepEqual(shown, []);
});
