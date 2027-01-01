// SPDX-License-Identifier: Apache-2.0
// The Rust lessons of the IDE: small programs, each with one thing to change (lessons/<id>.rs is where it starts).
// When it runs, the board itself is asked whether it is right.
//
//   what     what is new in it, in a sentence or two: `code` is marked
//   todo     the one thing to do
//   answer   [from, to] pairs that make the start into a right answer ("Show me", and tests/rust.mjs)
//   stops    the start does not build, on purpose: a piece of what the compiler says
//   source   (text) => is it done, for what the board cannot tell
//   ask      [{ send, want, wait }]: a line to the board, and what its answer has to be. want(answers so far) or a RegExp
//   again    the board needs the user's hand: asked over and over, with this said
//   reply    what an answer to that looks like: the board's other lines meanwhile are somebody else's
//   learnt   told when it is right
//   needs    ['net', 'button', 'led']: only for a board that has them
// {button} in a text is what the board calls its button.
export const PROJECT = 'rust-lessons';

export const LESSONS = [
  { id: 'light', title: 'The light', needs: ['led'],
    what: '`led(true)` lights the board\'s LED, and `Timer` waits: in milliseconds, a thousandth of a second each.',
    todo: 'Make the light ten times as fast: change both 1000s to 100, and press Run.',
    answer: [['1000', '100'], ['1000', '100']],
    source: (t) => [...t.matchAll(/after_millis\((\d+)\)/g)].length > 0 && [...t.matchAll(/after_millis\((\d+)\)/g)].every((m) => +m[1] <= 100),
    learnt: 'You changed a program and the board does as you say. That is all there is to it: the rest is more words.' },
  { id: 'command', title: 'A command of your own',
    what: 'The board answers to `++hello`. `match` picks the arm whose text is the same as the line that came.',
    todo: 'Give it a "joke" too: copy the "hello" line under itself, change the word and the answer.',
    answer: [['            "hello" => reply.text("Hello!\\n"),\n', '            "hello" => reply.text("Hello!\\n"),\n            "joke" => reply.text("There are 10 kinds of people: those who know binary and those who do not.\\n"),\n']],
    ask: [{ send: '++joke', want: /^(?!error)\S/ }],
    learnt: 'Your own command, and a button for it below. The arm `_` takes everything else: leave it out, and the program does not build.' },
  { id: 'compiler', title: 'The compiler helps',
    what: 'This one does not build. In Rust a value stays as it is, unless you say `mut`: that it may change.',
    todo: 'Press Run and read the red line: the compiler says what to write. Then ++sum gives 55.',
    answer: [['let total', 'let mut total']],
    stops: 'cannot assign twice to immutable variable',
    ask: [{ send: '++sum', want: /^55$/ }],
    learnt: 'A mistake the compiler finds is one you never look for on the board.' },
  { id: 'nothing', title: 'Not a number',
    what: '`parse()` gives `Ok(number)`, or `Err` when it is not one. The program has to say what happens then.',
    todo: 'Send ++f hot: it says 32 F, which is a lie. Make the Err arm answer an error: "error: a number, please".',
    answer: [['writeln!(reply, "{} F", fahrenheit(0))', 'writeln!(reply, "error: a number, please")']],
    ask: [{ send: '++f 25', want: /^77 F$/ }, { send: '++f hot', want: /^error: (?!unknown)/ }],
    learnt: 'There is no value that quietly means "nothing" in Rust: what can be missing says so in its type.' },
  { id: 'memory', title: 'The board remembers',
    what: '`struct` is what the program keeps. `&mut self` is leave to change it.',
    todo: 'Make ++count grow by one each time: write self.count += 1; where it says "here".',
    answer: [['// here', 'self.count += 1;']],
    ask: [{ send: '++count', want: /^\d+$/ }, { send: '++count', want: (a) => +a[1] === +a[0] + 1 }],
    learnt: 'It is in the memory until the board restarts: send ++rst, and it counts from the start again.' },
  { id: 'owner', title: 'One owner',
    what: 'Every value has one owner. `pulse(wire)` gives the pin away, so there is nothing left to give the second time.',
    todo: 'Lend it instead: pulse takes `pin: &mut Pin` (without the mut before it), and is called with `&mut wire`.',
    answer: [['mut pin: Pin', 'pin: &mut Pin'], ['pulse(wire)', 'pulse(&mut wire)'], ['pulse(wire)', 'pulse(&mut wire)']],
    stops: 'use of moved value: `wire`',
    ask: [{ send: '++pulse', want: /^two pulses$/ }],
    learnt: 'Two parts of a program can never drive the same pin, or fill the same buffer, by accident: it does not build.' },
  { id: 'together', title: 'Two things at once', needs: ['led', 'button'],
    what: '`blink()` never ends, so `count()` never gets its turn. `join` runs both: one goes on while the other waits.',
    todo: 'Make the two lines of app() one: join(blink(), count()).await; Run it, and press the {button} button of the board.',
    answer: [['blink().await;\n    count().await;', 'join(blink(), count()).await;']],
    ask: [{ send: '++presses', want: /^[1-9]\d*$/ }], reply: /^\d+$/, again: 'Now press the {button} button on the board.',
    learnt: 'The light and the button at the same time, with no operating system: at every `.await` the other one gets its turn.' },
  { id: 'network', title: 'On the network', needs: ['net'],
    what: 'The board fetches a page. Every step on the way can fail, and each `?` leaves at once if it does.',
    todo: 'Nothing to write: press Run, then {join}.',
    answer: [],
    ask: [{ send: '++get example.com', want: /^HTTP\/1\.\d \d+/, wait: 12000 }], reply: /^(HTTP|error: no answer)/, again: '{online}',
    learnt: 'Your board is on the internet, in Rust you can read. Now make something of your own: + in the project list, or ask Claude.' },
];

// What is on the boards that craft knows: a Pico has a LED and its BOOTSEL button
const bare = { led: false, button: null };      // a chip whose board may be anything
const HAS = {
  pico_w: { net: true }, pico2_w: { net: true }, tiny2040: { button: 'BOOT' },
  stm32f042: bare, stm32f072: bare, stm32l432: bare, xiao_nrf52840: { button: null }, nrf52dk: { button: 'BUTTON 1' },
  nucleo_h563zi: { button: 'blue' }, nucleo_h563zi_net: { button: 'blue', net: true, cable: true }, nucleo_g071rb: { button: 'blue' }, nucleo_wba55cg: { button: 'B1' },
  nucleo_wl33cc1: { button: 'B1' }, max32657: { button: 'SW2' }, same51_cnano: { button: 'SW0' }, pic32cm_cnano: { button: 'SW0' },
  efr32mg22: { button: null }, efr32mg24: { button: 'BTN0' }, simg301: { button: null }, cc2652: { button: 'BTN-1' },
  feather_esp32s3: { button: 'BOOT', net: true }, maker_esp32: { button: 'BOOT', net: true }, xiao_esp32c3: { led: false, button: 'BOOT', net: true }, xiao_esp32c6: { button: 'BOOT', net: true },
};
export const has = (board) => ({ led: true, button: 'BOOTSEL', net: false, ...HAS[board] });
// The lessons that one of the boards at least can take
export const lessonsFor = (...boards) => LESSONS.filter((l) => boards.some((b) => (l.needs || []).every((n) => has(b)[n])));
// A lesson's text, for one board
export const said = (text, board) => text.replace('{button}', has(board).button || 'user')
  .replace('{join}', has(board).cable ? 'put a network cable from your router into the board' : 'send ++wifi NAME PASSWORD of your own network. The board keeps it')
  .replace('{online}', has(board).cable ? 'Put a network cable from your router into the board; the board tells its address here when it has one.' : 'Send ++wifi NAME PASSWORD on the line below, with your own network\'s name and password; the board tells its address here when it has one.');

// The start made into a right answer
export function solve(lesson, text) {
  let at = 0;
  for (const [from, to] of lesson.answer) {
    const i = text.indexOf(from, at);
    if (i < 0) return null;
    text = text.slice(0, i) + to + text.slice(i + from.length);
    at = i + to.length;
  }
  return text;
}

// The lesson looked at: the text, then the board's answers. ask: (line, ms) -> its answer or null.
// { ok, why }: why in the user's words when it is not right yet
export async function check(lesson, text, ask) {
  if (lesson.source && !lesson.source(text)) return { ok: false, why: 'It runs, but not as asked yet.' };
  const got = [];
  for (const q of lesson.ask || []) {
    const a = await ask(q.send, q.wait || 2500);
    got.push(a);
    if (a == null) return { ok: false, why: `The board did not answer ${q.send}.` };
    if (!(q.want instanceof RegExp ? q.want.test(a) : q.want(got))) return { ok: false, why: `${q.send} gives "${a}": not yet.` };
  }
  return { ok: true };
}
