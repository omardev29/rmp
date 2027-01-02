#!/usr/bin/env node
// How much of its stack each web page uses while somebody plays it, held to a limit.
//
// Usage: node web_stack_test.js BASE_URL LIMIT_BYTES PAGE...
// Exit codes: 0 = every page under the limit, 1 = failure.
//
// ?ray_test_stack=1 paints the stack before main() (cmake/web/rmp_web.js), and
// rmpStack() says how far down the paint is gone: the deepest the game has been since it
// began. So each page is started, and played: keys, the mouse and clicks all over it,
// enough to go through its menus and into its scenes. It is not the scripts of
// tests/e2e/, which the browser cannot play; what those reach is measured natively, by
// the game itself (src/rmp/app/stack.cpp).
//
// Then the first of them is made to run out of it, and has to stop and say so.

'use strict';

const { chromium } = require('playwright');

const [base, limitText, ...pages] = process.argv.slice(2);
const limit = Number(limitText);
const AT_ONCE = 3;
const BOOT_TIMEOUT_MS = 60000;
const KEYS = ['Enter', 'ArrowDown', 'Space', 'ArrowRight', 'Enter', 'Escape', 'Tab', 'Enter', 'w', 'd'];
const ROUNDS = 30;
const NOTICE = /^rmp: the stack ran out/;

// A page, started: its own browser, for two games of one address share a process, and one
// that dies takes the others with it.
async function start(name, errors, logs) {
  const browser = await chromium.launch({
    args: [
      '--use-gl=swiftshader',
      '--enable-unsafe-swiftshader',
      '--no-sandbox',
      // On some virtual machines Chromium takes the signal of a wasm trap for a crash of
      // its own, and the tab dies where a player's says "memory access out of bounds".
      // With the check in the code and not in the signal, every machine says it.
      '--disable-features=WebAssemblyTrapHandler',
    ],
  });
  const page = await browser.newPage();
  page.on('pageerror', (err) => errors.push(err.message));
  page.on('console', (msg) => logs.push(msg.text()));
  await page.goto(`${base}/${name}?ray_test_stack=1`, { timeout: BOOT_TIMEOUT_MS });
  await page.waitForFunction(() => globalThis.rmpStack, null, { timeout: BOOT_TIMEOUT_MS });
  for (let waited = 0; !logs.some((l) => l.includes('RAY_TEST_BOOT_OK assets_failed=0 ')); waited += 250) {
    if (waited > BOOT_TIMEOUT_MS || errors.length > 0) throw new Error('it did not boot');
    await page.waitForTimeout(250);
  }
  return { browser, page };
}

// The end of the stack: with the pointer put a few bytes from it, the next frame has
// nowhere to go. The browser has to stop the game, and our line to say why.
async function runOut(name) {
  const errors = [];
  const logs = [];
  const { browser, page } = await start(name, errors, logs);
  await page.evaluate(() => globalThis.stackRestore(64));
  for (let waited = 0; waited < 10000 && !logs.some((l) => NOTICE.test(l)); waited += 100) {
    await page.waitForTimeout(100);
  }
  await browser.close();
  const said = logs.filter((l) => NOTICE.test(l)).length;
  const fine = said === 1 && errors.length > 0;
  console.log(
    `  ${fine ? 'ok  ' : 'FAIL'}  ${name}, out of stack: ` +
      (fine ? 'stopped, and said so' : `said ${said} times, and stopped by: ${errors.join(' | ') || 'nothing'}`)
  );
  return fine;
}

async function play(name) {
  let browser;
  let page;
  const errors = [];
  const logs = [];
  try {
    ({ browser, page } = await start(name, errors, logs));
    // Emscripten's own page has links above the game: one followed leaves it.
    await page.evaluate(() => document.querySelectorAll('a').forEach((link) => link.remove()));
    const canvas = await page.locator('canvas').boundingBox();
    const somewhere = (i) => [
      canvas.x + canvas.width * (((i * 97) % 100) / 100),
      canvas.y + canvas.height * (((i * 53) % 100) / 100),
    ];
    for (let i = 0; i < ROUNDS; i++) {
      await page.keyboard.press(KEYS[i % KEYS.length], { delay: 40 });
      await page.mouse.move(...somewhere(i));
      if (i % 3 === 0) await page.mouse.click(...somewhere(i));
      await page.waitForTimeout(50);
    }
    const { used, size } = await page.evaluate(() => globalThis.rmpStack());
    return { name, used, size, errors, logs };
  } catch (err) {
    return { name, used: 0, size: 0, errors: [String(err.message || err), ...errors], logs };
  } finally {
    if (browser) await browser.close();
  }
}

(async () => {
  if (!Number.isInteger(limit) || limit <= 0 || pages.length === 0) {
    console.error('usage: web_stack_test.js BASE_URL LIMIT_BYTES PAGE...');
    process.exit(2);
  }
  const queue = [...pages];
  const done = [];
  await Promise.all(
    Array.from({ length: AT_ONCE }, async () => {
      while (queue.length > 0) done.push(await play(queue.shift()));
    })
  );

  let bad = 0;
  for (const { name, used, size, errors, logs } of done.sort((a, b) => b.used - a.used)) {
    const fine = errors.length === 0 && used > 0 && used <= limit;
    if (!fine) bad++;
    console.log(
      `  ${fine ? 'ok  ' : 'FAIL'}  ${name.padEnd(44)} ${String(used).padStart(7)} bytes of stack, of ${size}`
    );
    errors.forEach((e) => console.log(`          ${e}`));
    if (errors.length > 0) logs.slice(-8).forEach((l) => console.log(`          | ${l}`));
  }
  const said = await runOut(pages[0]);
  if (bad > 0) {
    console.error(
      `FAIL: ${bad} page(s) used more than ${limit} bytes of stack, or did not run. A function keeps a ` +
        'big array of its own, or calls go too deep. Put it on the heap -- or, when it has to be there, raise ' +
        'WEB_STACK_USED_KB in tools/configure.py, and with it the least a game may ask for in [web] stack.'
    );
    process.exit(1);
  }
  if (!said) {
    console.error('FAIL: a game that runs out of stack does not stop with the line that says so');
    process.exit(1);
  }
  console.log(`PASS: ${done.length} pages, none over ${limit} bytes of stack`);
})().catch((err) => {
  console.error('FAIL: ' + ((err && err.message) || err));
  process.exit(1);
});
