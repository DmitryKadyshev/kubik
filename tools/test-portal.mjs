import assert from 'node:assert/strict';
import { readFile } from 'node:fs/promises';
import vm from 'node:vm';
import { fileURLToPath } from 'node:url';

const portalPath = fileURLToPath(new URL('../firmware/main/portal.html', import.meta.url));
const portalHtml = await readFile(portalPath, 'utf8');
const scriptMatch = portalHtml.match(/<script>\n([\s\S]*?)\n<\/script>/);
assert.ok(scriptMatch, 'В portal.html должен быть встроенный JavaScript');
const script = scriptMatch[1];
const elements = new Map();
const requests = [];
const state = {
  nets: [{ s: '<Гостевая & домашняя>', r: -60, l: true }],
  saved_nets: ['<Гостевая & домашняя>', 'Work'],
  scanning: false,
  device: 'K-1',
  server: 'wss://old.example/kubik/v1',
  phase: 'idle'
};

const getElement = (id) => {
  if (!elements.has(id)) {
    elements.set(id, {
      id,
      style: {}, dataset: {},
      setAttribute() {}, removeAttribute() {},
      value: '',
      textContent: '',
      innerHTML: '',
      className: '',
      disabled: false,
      type: id === 'pass' ? 'password' : 'text',
      placeholder: '',
      focus() {},
      getBoundingClientRect() { return {top: 0, bottom: 0, left: 0, right: 0, width: 0, height: 0}; },
      contains() { return false; },
      querySelectorAll() { return []; }
    });
  }
  return elements.get(id);
};

const context = {
  document: { getElementById: getElement, activeElement: null, addEventListener() {}, hidden: false },
  window: {
    innerHeight: 844,
    scrollTo(x, y) { assert.equal(x, 0); assert.equal(y, 0); },
    visualViewport: { height: 500, offsetTop: 0, addEventListener() {} }
  },
  Math, URL, innerHeight: 844, AbortController, clearTimeout() {},
  fetch(path, options) {
    requests.push({ path, options });
    const response = path === '/api/state' ? state : { ok: true };
    return Promise.resolve({ ok: true, json: () => Promise.resolve(response) });
  },
  setTimeout() {},
  JSON,
  String,
  Array
};
vm.createContext(context);
vm.runInContext(script, context);
await new Promise((resolve) => setImmediate(resolve));

assert.match(getElement('nets').innerHTML, /&lt;Гостевая &amp; домашняя&gt;/);
assert.doesNotMatch(portalHtml, /OpenClaw|Hermes|sdkToken|id="url"/);

assert.equal(getElement('actions').style.bottom, '344px', 'Кнопка перемещается над экранной клавиатурой');
context.window.visualViewport.offsetTop = 50;
context.positionActions();
assert.equal(getElement('actions').style.bottom, '294px', 'Прокрутка visual viewport учитывается');
context.window.visualViewport.height = 844;
context.window.visualViewport.offsetTop = 0;
context.positionActions();
assert.equal(getElement('actions').style.bottom, '0px', 'После закрытия клавиатуры кнопка возвращается вниз');
vm.runInContext("selectedNetworkName = 'Work'", context);
context.updatePasswordHint();
assert.match(getElement('passHint').textContent, /saved password/, 'Пароль сохраняется для каждой известной сети');
assert.equal(getElement('pass').placeholder, 'Optional', 'Короткая подсказка помещается в поле');
vm.runInContext("selectedNetworkName = 'New'", context);
context.updatePasswordHint();
assert.equal(getElement('pass').placeholder, '', 'Новая сеть требует свой пароль');
vm.runInContext("selectedNetworkName = '<Гостевая & домашняя>'", context);
getElement('pass').value = 'test-password';
await getElement('form').onsubmit({ preventDefault() {} });
const connectRequest = requests.find((request) => request.path === '/api/connect');
assert.ok(connectRequest, 'Форма отправляет запрос /api/connect');
assert.deepEqual(JSON.parse(connectRequest.options.body), {
  ssid: '<Гостевая & домашняя>',
  pass: 'test-password'
});
assert.equal(getElement('status').className, 'status show', 'После успешной отправки показывается статус подключения');
assert.equal(getElement('go').disabled, false, 'Кнопка формы разблокируется после ответа');

await getElement('rescan').onclick();
assert.ok(requests.some((request) => request.path === '/api/scan' && request.options.method === 'POST'));
assert.match(getElement('nets').innerHTML, /Looking for networks/, 'При обновлении списка показывается состояние поиска');
assert.match(portalHtml, /<html lang="en">/);
assert.doesNotMatch(portalHtml, /[А-Яа-яЁё]/);
console.log('Wi-Fi setup: saved networks, escaped SSID, keyboard, network-only request and rescan passed.');
