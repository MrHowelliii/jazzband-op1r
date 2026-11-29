/* Jazzbook lead sheets -> OP-1 songbook songs: chart, key, the melody field (encode / decode), and the songbook line.
 * Fixture: tests/melody-lead.json (two tunes written for this test, in jazzbook's leads/*.json format). With a jazzbook
 * checkout beside this repository (../jazzbook), every 462 Jazz Standards lead sheet round-trips too.
 * Also writes jazzband-op1r/out/melody_book.txt and melody_expect.txt for jazzband-op1r/test/melody_test.c. */
const assert = require('node:assert/strict');
const fs = require('node:fs'), path = require('node:path');
const C = require('../companion-core.js');
let n = 0; const ok = (c, m) => { assert.ok(c, m); n++; };
const leads = JSON.parse(fs.readFileSync(path.join(__dirname, 'melody-lead.json'), 'utf8'));
const [a, b] = leads.map(C.leadToSong);

/* the form: pickup, bars 1-3 with the first ending, back, bar 1-2, the second ending, the last bar */
ok(a.chart === '*A F^7 | G-7 C7b9 | A-7 D7 | G-7 C7 | *A F^7 | G-7 C7b9 | G-7 C7 | F6 |', `chart: ${a.chart}`);   // the repeat marks A again, as jazzbook does
ok(a.key === 5 && !a.minor && a.tempo === 160 && a.style === 0 && a.op1 === false, 'F major, 160, swing, not selected yet');
ok(b.chart.startsWith('T34 *A A-6 | Bh7 E7b9 | A-6 | % |') && b.key === 9 && b.minor && b.style === 1, `waltz: ${b.chart}, key ${b.key}`);
const m = C.decodeMelody(a.melody);
ok(m.pickup === 48, 'the pickup bar: as long as the notes in it reach (a whole bar here)');
ok(m.notes[0].a === -24 && m.notes[0].d === 12 && m.notes[0].p === 65 && m.notes[1].a === -12 && m.notes[1].p === 67, 'pickup: F G, quarters on beats 3 and 4');
ok(m.notes[2].a === 0 && m.notes[2].d === 24 && m.notes[2].p === 69, 'bar 1: A half note');
ok(m.notes[5].a === 48 && m.notes[5].d === 48 && m.notes[5].p === 69, 'bar 2: a whole A (a tie marked with nothing to tie to starts a note)');
const tri = m.notes.filter(x => x.a >= 96 && x.a < 108);
ok(tri.length === 3 && tri.every(x => x.d === 4) && tri.map(x => x.p).join() === '74,73,72', 'bar 3: an 8th-note triplet D C# C');
ok(m.notes.some(x => x.a === 144 && x.p === 67 && x.d === 48), 'first ending: G whole note in bar 4');
ok(m.notes.filter(x => x.a >= 192 && x.a < 288).length === 4, 'bars 5-6 (the repeat) replay bars 1-2');
const last = m.notes[m.notes.length - 1];
ok(last.a === 7 * 48 && last.p === 65 && last.d === 48, 'the last bar: F whole note');
ok(m.notes.every((x, i) => i === 0 || x.a >= m.notes[i - 1].a + m.notes[i - 1].d), 'no overlaps');
/* every encoding path: a pair from the table, an escape, a big pitch jump */
const odd = [{ a: 0, d: 5, p: 40 }, { a: 7, d: 200, p: 90 }, { a: 300, d: 6, p: 91 }];
const r = C.decodeMelody(C.encodeMelody(odd, 3));
ok(JSON.stringify(r.notes) === JSON.stringify(odd) && r.pickup === 3, 'escapes round-trip');

/* the songbook line: field 7 is the melody, field 6 is written so field 7 has its place */
const OPDscope = (() => { const vm = require('node:vm'); const html = fs.readFileSync(path.join(__dirname, '../Jazz Band.html'), 'utf8');
  const s = { TextEncoder, TextDecoder, console }; vm.createContext(s);
  vm.runInContext(html.match(/<script id="engine-src"[^>]*>([\s\S]*?)<\/script>/)[1], s);
  vm.runInContext(html.match(/<script id="opdata-src"[^>]*>([\s\S]*?)<\/script>/)[1], s); return s; })();
const book = OPDscope.OPD.buildSongbook([{ ...a, ballad: 0 }, { ...b, ballad: b.style }]);
const lines = new TextDecoder().decode(book.text).split('\n');
ok(lines[0].split(';').length === 8 && lines[0].split(';')[5] === '160' && lines[0].split(';')[6] === '160' && lines[0].split(';')[7] === a.melody, 'line: tempo, tempo, melody');
ok(lines[1].split(';')[3] === '1', 'the waltz is a ballad');
ok(book.melodies === 2 && book.samples, 'small enough for disk mode too');
ok(C.validateSongs([a], OPDscope.JB.parseChart)[0].melody === a.melody, 'the library keeps the melody');
ok(C.songbookText([{ ...a, ballad: 0 }, { ...b, ballad: b.style }]) === new TextDecoder().decode(book.text), 'companion-core songbookText = the page\'s');
{ const u = C.buildUsbSongbook([a, b]); ok(C.validatePlugin(u.file).name === 'jbsongs' && u.melodies === 2 && u.count === 2, 'buildUsbSongbook: a jbsongs.op1p'); }
{ const up = C.leadToSong(leads[0], { transpose: 2, tempo: 132, feel: 6 }), m2 = C.decodeMelody(up.melody);
  ok(up.key === 7 && up.chart.startsWith('*A G^7 | A-7 D7b9') && up.tempo === 132 && up.style === 2, `transposed to G, 132, samba -> bossa: ${up.chart.slice(0, 30)}`);
  ok(m2.notes.every((x, i) => x.p === m.notes[i].p + 2 && x.a === m.notes[i].a), 'the melody moves with it'); }
{ const chords = C.leadToSong({ title: 'Chords Only', key: 0, bars: [{ c: [[0, 'C6', 'C6']] }, { c: [[0, 'G7', 'G7']] }] });
  ok(!chords.melody && chords.chart === '*A C6 | G7 |', 'a chart without notes: no melody field'); }
fs.mkdirSync(path.join(__dirname, '../jazzband-op1r/out'), { recursive: true });
fs.writeFileSync(path.join(__dirname, '../jazzband-op1r/out/melody_book.txt'), new TextDecoder().decode(book.text));
fs.writeFileSync(path.join(__dirname, '../jazzband-op1r/out/melody_expect.txt'),
  [a, b].map(s => C.decodeMelody(s.melody).notes.map(x => `${x.a} ${x.d} ${x.p}`).join(' ')).join('\n') + '\n');

/* every 462 Jazz Standards lead sheet, when a jazzbook checkout is next to this repository */
const jb = path.join(__dirname, '../../jazzbook/leads/462jazz.json');
if (fs.existsSync(jb)) {
  const all = JSON.parse(fs.readFileSync(jb, 'utf8')); let notes = 0, bytes = 0;
  for (const lead of all) {
    const s = C.leadToSong(lead), d = C.decodeMelody(s.melody);
    ok(C.encodeMelody(d.notes, d.pickup) === s.melody && d.notes.length > 0, `${lead.title}: round trip`);
    ok(OPDscope.JB.parseChart(s.chart, 0).length > 0 && OPDscope.JB.parseChart(s.chart, 0).length <= 128, `${lead.title}: chart`);
    notes += d.notes.length; bytes += s.melody.length;
  }
  console.log(`jazzbook: ${all.length} lead sheets, ${notes} notes, ${(bytes / notes).toFixed(2)} characters a note`);
} else console.log('(no ../jazzbook checkout: the fixture only)');
console.log(`melody: ${n} checks passed`);
