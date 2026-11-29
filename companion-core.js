/* Jazz Band companion: local library and OP1r plugin transfer.
 * Protocol reference: pcppcp/op1r-src tools/op1push.py and synth_sdk/make_plugin.py.
 * This module never sends firmware, bootloader, sample-slot, or database files.
 */
var JazzCompanion = (() => {
  'use strict';
  const text = new TextEncoder(), decoder = new TextDecoder();
  const HEADER = [0xf0, 0, 0x20, 0x76, 0x7d];
  function u32(n) { return Uint8Array.of(n & 255, n >>> 8 & 255, n >>> 16 & 255, n >>> 24 & 255); }
  function join(...parts) {
    const out = new Uint8Array(parts.reduce((n, p) => n + p.length, 0));
    let offset = 0; for (const p of parts) { out.set(p, offset); offset += p.length; } return out;
  }
  function crc32(data) {
    let crc = 0xffffffff;
    for (const b of data) { crc ^= b; for (let k = 0; k < 8; k++) crc = crc >>> 1 ^ (crc & 1 ? 0xedb88320 : 0); }
    return (crc ^ 0xffffffff) >>> 0;
  }
  function pack7(bytes) {
    const out = [];
    for (let i = 0; i < bytes.length; i += 7) {
      const g = bytes.subarray(i, i + 7); let high = 0;
      for (let k = 0; k < g.length; k++) high |= (g[k] >>> 7) << k;
      out.push(high, ...Array.from(g, b => b & 127));
    }
    return Uint8Array.from(out);
  }
  function unpack7(bytes) {
    const out = [];
    for (let i = 0; i < bytes.length;) {
      const high = bytes[i++];
      for (let k = 0; k < 7 && i < bytes.length; k++) out.push(bytes[i++] | ((high >>> k) & 1) << 7);
    }
    return Uint8Array.from(out);
  }
  function message(cmd, seq, payload = new Uint8Array()) {
    const out = join(Uint8Array.from([...HEADER, cmd, seq & 127, seq >>> 7 & 127]), pack7(payload), Uint8Array.of(247));
    if (out.length > 256) throw Error('MIDI message exceeds OP1r limit');
    return out;
  }
  function reply(bytes) {
    if (bytes.length < 10 || bytes[bytes.length - 1] !== 247 || !HEADER.every((b, i) => bytes[i] === b) || !(bytes[5] & 64)) return null;
    const payload = unpack7(bytes.slice(8, -1));
    return { cmd: bytes[5] & 63, seq: bytes[6] | bytes[7] << 7, status: payload[0], data: payload.slice(1) };
  }
  const SOUND_PACKS = ['jbpiano', 'jbbass', 'jbguitar', 'jbdrums', 'jbnylon'];
  /* ---- plugin memory: op1r loads every plugin file at boot into one budget (plugload.c TOTAL_CAP, 4 MB, image + bss);
   * a file that does not fit is refused. Loaded sizes of op1r 73's plugins (built from its sources): name -> [bytes, kind]. */
  const MEM_CAP = 4096 * 1024;
  const OP1R_MEM = {"aether":[9488,"synth"],"amp":[32464,"synth"],"arc":[19248,"synth"],"bloodmoon":[4700,"synth"],"blot":[8372,"synth"],"brassophone":[35956,"synth"],"bubbler":[131436,"fx"],"chord":[13076,"seq"],"clouds":[50152,"fx"],"dddd":[28184,"synth"],"delayed":[116016,"fx"],"dots":[102116,"seq"],"drumplus":[41260,"drum"],"elg":[16820,"synth"],"ente":[12260,"fx"],"euclid":[23204,"seq"],"eva":[21748,"synth"],"father":[16164,"fx"],"fmbell":[1724,"synth"],"granular":[53576,"synth"],"grids":[13188,"seq"],"hail":[26448,"fx"],"hollowsaint":[36600,"synth"],"in_a_room":[20792,""],"juni":[18064,"synth"],"juni_chorus":[20208,"fx"],"mbira":[23616,"synth"],"mixtur":[6544,"synth"],"moai":[55316,"synth"],"monolit":[14912,"synth"],"nostromo":[41616,"fx"],"oracle":[12472,"seq"],"palme":[11968,"fx"],"peal":[11672,"seq"],"perc":[89832,"drum"],"percsyn":[40924,"synth"],"pew":[18804,"synth"],"pitch_delay":[14596,""],"rackverb":[57808,"fx"],"randomiser":[16532,"tool"],"reactor":[16176,"synth"],"reedie":[56124,"synth"],"reverb":[3968,"fx"],"samplerplus":[40860,"sampler"],"sid":[23364,"synth"],"sister":[38816,"fx"],"snowglobe":[152744,"fx"],"steve":[719748,"fx"],"stutter":[4992,"fx"],"supersaw":[5400,"synth"],"taffy":[21636,"synth"],"tape":[7772,"fx"],"vapora":[477568,"synth"],"washer":[15864,"fx"],"wavetable":[28736,"synth"],"windwood":[49356,"synth"]};
  const JB_MEM = { jazzband: 255576 };                     /* loaded size (image + bss) of the current build; jbsongs: its file size */
  const KEEP = ['jazzband', 'jbsongs', ...SOUND_PACKS, 'samplerplus', 'drumplus', 'perc'];   /* never suggested for removal */
  function pluginMem(name, fileBytes) {
    if (JB_MEM[name]) return JB_MEM[name];
    if (name === 'jbsongs') return fileBytes;                                 /* sized to its songs (8 KB .. 96 KB): no .bss */
    if (SOUND_PACKS.includes(name)) return fileBytes;                       /* no .bss: the image is the file, near enough */
    if (OP1R_MEM[name]) return OP1R_MEM[name][0];
    return Math.round(fileBytes * 1.5);                                      /* unknown plugin: its .bss is not known */
  }
  /* installed: [{name, size}] from the OP-1 -> memory now, and the smallest set of the largest synths / FX to remove so
   * everything fits with `headroom` to spare (sequencers, drum and sampler engines last, Jazz Band's own never) */
  function planMemory(installed, headroom = 64 * 1024) {
    const rows = installed.map(p => ({ ...p, mem: pluginMem(p.name, p.size), kind: (OP1R_MEM[p.name] || [])[1] || (p.name.startsWith('jb') ? 'jazz band' : ''),
                                       known: !!(JB_MEM[p.name] || OP1R_MEM[p.name] || SOUND_PACKS.includes(p.name) || p.name === 'jbsongs') }));
    const used = rows.reduce((n, r) => n + r.mem, 0), need = used + headroom - MEM_CAP;
    const order = rows.filter(r => !KEEP.includes(r.name))
      .sort((a, b) => ((['fx', 'synth'].includes(b.kind) ? 1 : 0) - (['fx', 'synth'].includes(a.kind) ? 1 : 0)) || b.mem - a.mem);
    const remove = []; let freed = 0;
    for (const r of order) { if (freed >= need) break; remove.push(r.name); freed += r.mem; }
    return { rows, used, cap: MEM_CAP, need: Math.max(0, need), remove, after: used - freed, fits: used - freed + headroom <= MEM_CAP };
  }
  /* will these .op1p files fit in op1r's 4 MB once installed? installed: [{name, size}] (Updater.listPlugins); a file
   * replaces the installed one of the same name. op1r skips a plugin that doesn't fit when it starts, silently. */
  function roomFor(installed, files) {
    const add = files.map(b => validateAnyPlugin(b)), names = new Set(add.map(a => a.name));
    const kept = installed.filter(p => !names.has(p.name)).reduce((n, p) => n + pluginMem(p.name, p.size), 0);
    const after = kept + add.reduce((n, a) => n + a.memory, 0);
    return { fits: after <= MEM_CAP, after, cap: MEM_CAP, short: Math.max(0, after - MEM_CAP), files: add };
  }
  /* before sending: list what is installed and stop with a clear message when the files won't fit (an op1r without
   * the list command: no check) */
  async function ensureRoom(client, files) {
    let list; try { list = await client.listPlugins(); } catch (e) { return null; }
    const r = roomFor(list, files);
    if (!r.fits) {
      const what = r.files.map(a => a.name).join(', '), kb = n => `${Math.ceil(n / 1024).toLocaleString()} KB`;
      throw Error(`Not enough room on the OP-1 for ${what}: with ${r.files.length > 1 ? 'them' : 'it'} the plugins would need ${kb(r.after)} of op1r's 4,096 KB, ${kb(r.short)} too much, and the OP-1 would skip one when it starts. Remove plugins you don't use first (Room on your OP-1), then send again.`);
    }
    return r;
  }
  function validatePluginName(name) { return /^[a-z0-9_ +\-]{1,15}$/.test(name); }
  const PLUGIN_NAMES = ['jazzband', 'jbsongs', ...SOUND_PACKS];
  function validatePlugin(bytes) {
    if (bytes.length < 92 || bytes.length > 2 * 1024 * 1024) throw Error('Choose a compiled Jazz Band .op1p file (maximum 2 MB)');
    const d = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength), tail = bytes.length - 16;
    const offset = d.getUint32(tail + 4, true), size = d.getUint32(tail + 8, true);
    if (d.getUint32(tail, true) !== 0x5431504f || size < 76 || offset + size !== tail) throw Error('Invalid OP1r plugin footer');
    if (crc32(bytes.subarray(offset, tail)) !== d.getUint32(tail + 12, true)) throw Error('Plugin checksum does not match');
    if (d.getUint32(offset, true) !== 0x5031504f || d.getUint32(offset + 4, true) !== 1 || d.getUint32(offset + 8, true) !== 1 || d.getUint32(offset + 12, true) !== 1) throw Error('Expected an API 1 OP1r FX plugin');
    const name = decoder.decode(bytes.subarray(offset + 16, offset + 32)).split('\0')[0];
    if (!PLUGIN_NAMES.includes(name)) throw Error('Only the jazzband, jbsongs and sound pack (jbpiano, jbbass, jbguitar, jbdrums, jbnylon) plugins can be installed here');
    return { name, bytes: bytes.length };
  }
  /* any op1r plugin (synth, FX, sequencer, drum, sampler, tool): the loader's own header, image, entry, relocation and
   * import-table checks (op1p.h / op1p_load.c), as in plugin-uploader/protocol.js */
  const PLUGIN_KINDS = ['Synth', 'Effect', 'Sequencer', 'Drum', 'Sampler', 'Tool'];
  function validateAnyPlugin(bytes) {
    if (!(bytes instanceof Uint8Array) || bytes.length < 92 || bytes.length > 8 * 1024 * 1024) throw Error('Choose a compiled .op1p file, up to 8 MB.');
    const d = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength), tail = bytes.length - 16;
    const off = d.getUint32(tail + 4, true), len = d.getUint32(tail + 8, true);
    if (d.getUint32(tail, true) !== 0x5431504f || off % 4 || len < 76 || off + len !== tail) throw Error('Not an OP1r plugin (bad footer). Unzip downloads first.');
    if (crc32(bytes.subarray(off, tail)) !== d.getUint32(tail + 12, true)) throw Error('Plugin checksum does not match: the file is damaged.');
    const word = n => d.getUint32(off + n, true);
    if (word(0) !== 0x5031504f || word(4) !== 1 || word(8) !== 1) throw Error('Needs an OP1r format 1 / API 1 plugin.');
    const kind = PLUGIN_KINDS[word(12)];
    if (!kind) throw Error('Unknown plugin type.');
    const raw = bytes.subarray(off + 16, off + 32), end = raw.indexOf(0);
    const name = decoder.decode(raw.subarray(0, end < 0 ? 16 : end));
    if (end < 1 || !validatePluginName(name)) throw Error('Invalid plugin name.');
    const image = word(32), bss = word(36), entry = word(40), screen = word(44), relocs = word(68), imports = word(72);
    if (image < 4 || image > 2097152 || image % 4 || bss > 2097152 || image > len - 76 || relocs > (len - 76 - image) / 16 || imports > 32)
      throw Error('Invalid plugin image or relocation sizes.');
    if (entry % 4 || entry > image - 4 || (screen !== 0xffffffff && (screen % 4 || screen > image - 4))) throw Error('Invalid plugin entry or screen offset.');
    let pos = off + 76 + image + relocs * 16;
    for (let i = 0; i < imports; i++) {
      const start = pos;
      while (pos < tail && bytes[pos]) pos++;
      if (pos >= tail || pos === start || pos - start > 31) throw Error('Invalid plugin import table.');
      pos++;
    }
    for (let i = 0; i < relocs; i++) {
      const p = off + 76 + image + i * 16, at = d.getUint32(p, true), type = d.getUint32(p + 4, true), target = d.getUint32(p + 8, true);
      const width = type === 1 ? 4 : 2;
      if (![1, 2, 3].includes(type) || at % width || at > image - width || (target & 0x80000000 ? (target & 0x7fffffff) >= imports : target > image + bss))
        throw Error('Invalid plugin relocation.');
    }
    return { name, kind, bytes: bytes.length, memory: image + bss };
  }
  /* ---- songbook over USB: a jbsongs.op1p made from the compiled template (jbsongs.h): fill len, sum, count and the
   * text, then fix the trailer CRC. The OP-1 installs it like a plugin (T1, restart); jazzband finds it at boot. */
  /* SONGS_TEMPLATE begin: generated by make_songs_template.py from compiled jbsongs.op1p files; do not edit */
  const SONGS_TEMPLATES = [
    { prefix: 'PD94bWwgdmVyc2lvbj0iMS4wIiBlbmNvZGluZz0idXRmLTgiPz4KPHN2ZyB2ZXJzaW9uPSIxLjEiIHhtbG5zPSJodHRwOi8vd3d3LnczLm9yZy8yMDAwL3N2ZyIgd2lkdGg9IjMyMHB4IiBoZWlnaHQ9IjE2MHB4IiB2aWV3Qm94PSIwIDAgMzIwIDE2MCI+CjwhLS0gamF6emJhbmQgc2NyZWVuOiBldmVyeXRoaW5nIGlzIGRyYXduIGJ5IHRoZSBjb2RlIChzdHJva2UgdGV4dCk7IHRoaXMgZnJhbWUgb25seSBob2xkcyB0aGUgY2FudmFzIC0tPgo8bGluZSBmaWxsPSJub25lIiBzdHJva2U9IiMwMDAwMDAiIHN0cm9rZS13aWR0aD0iMSIgeDE9IjAiIHkxPSIxNTkiIHgyPSIxIiB5Mj0iMTU5Ii8+Cjwvc3ZnPgoAAAAAT1AxUAEAAAABAAAAAQAAAGpic29uZ3MAAAAAAAAAAABEIgAAAAAAAIABAABsAQAAAAAAAAAAAAAAAAAAAAAAAAIAAAAjAAAAAwAAABAAAAAQAAAAEAAAABAAAADtBWcBSuGjAWZuCuHItGIASuGjAQrhkLRiADgwQOEAAADhfAGwsSDhAARwsUDhAAAA4bQhMLFN4QAAIOFmBvCwIuEAYCHhAEAHMA3hgAEA44EAKKIADGEcdjAoouZkCDAKYAYwAONxACmiCQxC4QAAQeEAAALhpCEB4awhCgcA418AKKIADFUcQOEAAEXhAAAA4XQBBeF4AbCxIOEACHCxNrHwsILhAOAh4QBABzAA41EAQOEAACbhAAQA4dAhGmC1sXaxMLH2sHpPIeEAQAcwAONAAEDhAAAA4fwhOmC1sXaxMLH2sHJPIeEAQAcwAOMxAEDhAAAA4SAiCmC1sXaxMLH2sAcwik8h4QBAAOMiAKZtJwGtBRAAdjDmZEHhAAAB4cghBjAA4wsAKKIADK0XReEAAAXheAEFMK8vCeEAAEnhAA5RAAnhAAFJ4QAOUQAJ4QACSeEADlEAAAAMAAAAEAAAAADtlf9vcXP//////wAAAAAEAAAAysLTxwgAAABKQkpTT05HMQAAAAAAAAAAAAAAAA==',
      gap: 8192, fields: 832, text: 844, binOff: 348, mem: 8772,
      suffix: 'IFNPTkcAAAAgU09OR1MAAEpBWlogQkFORCBTT05HQk9PSwAARU1QVFkAAABTRU5UIEJZIFVTQiBGUk9NIFRIRSBKQVpaIEJBTkQgQ09NUEFOSU9OAAAAAFRISVMgRlggRE9FUyBOT1RISU5HIFRPIFRIRSBTT1VORAAAAFBMQVkgV0lUSCBKQVpaQkFORCBBUyBUSEUgTUFTVEVSIEZYAC4AAAACAAAAfAEAAAAAAAAyAAAAAwAAAHwBAAAAAAAAPgAAAAIAAAC0IQAAAAAAAEIAAAADAAAAtCEAAAAAAABIAAAAAgAAAIABAAAAAAAAXAAAAAMAAACAAQAAAAAAAH4AAAACAAAApCEAAAAAAACCAAAAAgAAAKwhAAAAAAAAhgAAAAMAAACkIQAAAAAAAIoAAAADAAAArCEAAAAAAACaAAAAAgAAAHQBAAAAAAAAngAAAAIAAAB4AQAAAAAAAKIAAAADAAAAdAEAAAAAAACmAAAAAwAAAHgBAAAAAAAAxAAAAAIAAADQIQAAAAAAAMwAAAADAAAA0CEAAAAAAADmAAAAAgAAAPwhAAAAAAAA6gAAAAMAAAD8IQAAAAAAAAQBAAACAAAAICIAAAAAAAAIAQAAAwAAACAiAAAAAAAALgEAAAIAAADIIQAAAAAAADIBAAADAAAAyCEAAAAAAABCAQAAAgAAAHgBAAAAAAAARgEAAAMAAAB4AQAAAAAAAE4BAAADAAAAAAAAgAAAAABSAQAAAgAAAAAAAIAAAAAAWAEAAAMAAAABAACAAAAAAFwBAAACAAAAAQAAgAAAAABiAQAAAwAAAAIAAIAAAAAAZgEAAAIAAAACAACAAAAAAGwBAAABAAAADAAAAAAAAABwAQAAAQAAABAAAAAAAAAAgAEAAAEAAAAAAAAAAAAAAIQBAAABAAAABAAAAAAAAACMAQAAAQAAAAgAAAAAAAAAc3FfY2F0AHNxX251bQBzcV90ZXh0AGF1dGhvcj1CcmFuZG9uCk9QMVRcAQAA5SQAADJtD4c=' },
    { prefix: 'PD94bWwgdmVyc2lvbj0iMS4wIiBlbmNvZGluZz0idXRmLTgiPz4KPHN2ZyB2ZXJzaW9uPSIxLjEiIHhtbG5zPSJodHRwOi8vd3d3LnczLm9yZy8yMDAwL3N2ZyIgd2lkdGg9IjMyMHB4IiBoZWlnaHQ9IjE2MHB4IiB2aWV3Qm94PSIwIDAgMzIwIDE2MCI+CjwhLS0gamF6emJhbmQgc2NyZWVuOiBldmVyeXRoaW5nIGlzIGRyYXduIGJ5IHRoZSBjb2RlIChzdHJva2UgdGV4dCk7IHRoaXMgZnJhbWUgb25seSBob2xkcyB0aGUgY2FudmFzIC0tPgo8bGluZSBmaWxsPSJub25lIiBzdHJva2U9IiMwMDAwMDAiIHN0cm9rZS13aWR0aD0iMSIgeDE9IjAiIHkxPSIxNTkiIHgyPSIxIiB5Mj0iMTU5Ii8+Cjwvc3ZnPgoAAAAAT1AxUAEAAAABAAAAAQAAAGpic29uZ3MAAAAAAAAAAABEQgAAAAAAAIABAABsAQAAAAAAAAAAAAAAAAAAAAAAAAIAAAAjAAAAAwAAABAAAAAQAAAAEAAAABAAAADtBWcBSuGjAWZuCuHItGIASuGjAQrhkLRiADgwQOEAAADhfAGwsSDhAARwsUDhAAAA4bRBMLFN4QAAIOFmBvCwIuEAYCHhAEAHMA3hgAEA44EAKKIADGEcdjAoouZkCDAKYAYwAONxACmiCQxC4QAAQeEAAALhpEEB4axBCgcA418AKKIADFUcQOEAAEXhAAAA4XQBBeF4AbCxIOEACHCxNrHwsILhAOAh4QBABzAA41EAQOEAACbhAAQA4dBBGmC1sXaxMLH2sHpPIeEAQAcwAONAAEDhAAAA4fxBOmC1sXaxMLH2sHJPIeEAQAcwAOMxAEDhAAAA4SBCCmC1sXaxMLH2sAcwik8h4QBAAOMiAKZtJwGtBRAAdjDmZEHhAAAB4chBBjAA4wsAKKIADK0XReEAAAXheAEFMK8vCeEAAEnhAA5RAAnhAAFJ4QAOUQAJ4QACSeEADlEAAAAMAAAAEAAAAADtlf9vcXP//////wAAAAAEAAAAysLTxwgAAABKQkpTT05HMQAAAAAAAAAAAAAAAA==',
      gap: 16384, fields: 832, text: 844, binOff: 348, mem: 16964,
      suffix: 'IFNPTkcAAAAgU09OR1MAAEpBWlogQkFORCBTT05HQk9PSwAARU1QVFkAAABTRU5UIEJZIFVTQiBGUk9NIFRIRSBKQVpaIEJBTkQgQ09NUEFOSU9OAAAAAFRISVMgRlggRE9FUyBOT1RISU5HIFRPIFRIRSBTT1VORAAAAFBMQVkgV0lUSCBKQVpaQkFORCBBUyBUSEUgTUFTVEVSIEZYAC4AAAACAAAAfAEAAAAAAAAyAAAAAwAAAHwBAAAAAAAAPgAAAAIAAAC0QQAAAAAAAEIAAAADAAAAtEEAAAAAAABIAAAAAgAAAIABAAAAAAAAXAAAAAMAAACAAQAAAAAAAH4AAAACAAAApEEAAAAAAACCAAAAAgAAAKxBAAAAAAAAhgAAAAMAAACkQQAAAAAAAIoAAAADAAAArEEAAAAAAACaAAAAAgAAAHQBAAAAAAAAngAAAAIAAAB4AQAAAAAAAKIAAAADAAAAdAEAAAAAAACmAAAAAwAAAHgBAAAAAAAAxAAAAAIAAADQQQAAAAAAAMwAAAADAAAA0EEAAAAAAADmAAAAAgAAAPxBAAAAAAAA6gAAAAMAAAD8QQAAAAAAAAQBAAACAAAAIEIAAAAAAAAIAQAAAwAAACBCAAAAAAAALgEAAAIAAADIQQAAAAAAADIBAAADAAAAyEEAAAAAAABCAQAAAgAAAHgBAAAAAAAARgEAAAMAAAB4AQAAAAAAAE4BAAADAAAAAAAAgAAAAABSAQAAAgAAAAAAAIAAAAAAWAEAAAMAAAABAACAAAAAAFwBAAACAAAAAQAAgAAAAABiAQAAAwAAAAIAAIAAAAAAZgEAAAIAAAACAACAAAAAAGwBAAABAAAADAAAAAAAAABwAQAAAQAAABAAAAAAAAAAgAEAAAEAAAAAAAAAAAAAAIQBAAABAAAABAAAAAAAAACMAQAAAQAAAAgAAAAAAAAAc3FfY2F0AHNxX251bQBzcV90ZXh0AGF1dGhvcj1CcmFuZG9uCk9QMVRcAQAA5UQAAKbMLaY=' },
    { prefix: 'PD94bWwgdmVyc2lvbj0iMS4wIiBlbmNvZGluZz0idXRmLTgiPz4KPHN2ZyB2ZXJzaW9uPSIxLjEiIHhtbG5zPSJodHRwOi8vd3d3LnczLm9yZy8yMDAwL3N2ZyIgd2lkdGg9IjMyMHB4IiBoZWlnaHQ9IjE2MHB4IiB2aWV3Qm94PSIwIDAgMzIwIDE2MCI+CjwhLS0gamF6emJhbmQgc2NyZWVuOiBldmVyeXRoaW5nIGlzIGRyYXduIGJ5IHRoZSBjb2RlIChzdHJva2UgdGV4dCk7IHRoaXMgZnJhbWUgb25seSBob2xkcyB0aGUgY2FudmFzIC0tPgo8bGluZSBmaWxsPSJub25lIiBzdHJva2U9IiMwMDAwMDAiIHN0cm9rZS13aWR0aD0iMSIgeDE9IjAiIHkxPSIxNTkiIHgyPSIxIiB5Mj0iMTU5Ii8+Cjwvc3ZnPgoAAAAAT1AxUAEAAAABAAAAAQAAAGpic29uZ3MAAAAAAAAAAABEggAAAAAAAIABAABsAQAAAAAAAAAAAAAAAAAAAAAAAAIAAAAjAAAAAwAAABAAAAAQAAAAEAAAABAAAADtBWcBSuGjAWZuCuHItGIASuGjAQrhkLRiADgwQOEAAADhfAGwsSDhAARwsUDhAAAA4bSBMLFN4QAAIOFmBvCwIuEAYCHhAEAHMA3hgAEA44EAKKIADGEcdjAoouZkCDAKYAYwAONxACmiCQxC4QAAQeEAAALhpIEB4ayBCgcA418AKKIADFUcQOEAAEXhAAAA4XQBBeF4AbCxIOEACHCxNrHwsILhAOAh4QBABzAA41EAQOEAACbhAAQA4dCBGmC1sXaxMLH2sHpPIeEAQAcwAONAAEDhAAAA4fyBOmC1sXaxMLH2sHJPIeEAQAcwAOMxAEDhAAAA4SCCCmC1sXaxMLH2sAcwik8h4QBAAOMiAKZtJwGtBRAAdjDmZEHhAAAB4ciBBjAA4wsAKKIADK0XReEAAAXheAEFMK8vCeEAAEnhAA5RAAnhAAFJ4QAOUQAJ4QACSeEADlEAAAAMAAAAEAAAAADtlf9vcXP//////wAAAAAEAAAAysLTxwgAAABKQkpTT05HMQAAAAAAAAAAAAAAAA==',
      gap: 32768, fields: 832, text: 844, binOff: 348, mem: 33348,
      suffix: 'IFNPTkcAAAAgU09OR1MAAEpBWlogQkFORCBTT05HQk9PSwAARU1QVFkAAABTRU5UIEJZIFVTQiBGUk9NIFRIRSBKQVpaIEJBTkQgQ09NUEFOSU9OAAAAAFRISVMgRlggRE9FUyBOT1RISU5HIFRPIFRIRSBTT1VORAAAAFBMQVkgV0lUSCBKQVpaQkFORCBBUyBUSEUgTUFTVEVSIEZYAC4AAAACAAAAfAEAAAAAAAAyAAAAAwAAAHwBAAAAAAAAPgAAAAIAAAC0gQAAAAAAAEIAAAADAAAAtIEAAAAAAABIAAAAAgAAAIABAAAAAAAAXAAAAAMAAACAAQAAAAAAAH4AAAACAAAApIEAAAAAAACCAAAAAgAAAKyBAAAAAAAAhgAAAAMAAACkgQAAAAAAAIoAAAADAAAArIEAAAAAAACaAAAAAgAAAHQBAAAAAAAAngAAAAIAAAB4AQAAAAAAAKIAAAADAAAAdAEAAAAAAACmAAAAAwAAAHgBAAAAAAAAxAAAAAIAAADQgQAAAAAAAMwAAAADAAAA0IEAAAAAAADmAAAAAgAAAPyBAAAAAAAA6gAAAAMAAAD8gQAAAAAAAAQBAAACAAAAIIIAAAAAAAAIAQAAAwAAACCCAAAAAAAALgEAAAIAAADIgQAAAAAAADIBAAADAAAAyIEAAAAAAABCAQAAAgAAAHgBAAAAAAAARgEAAAMAAAB4AQAAAAAAAE4BAAADAAAAAAAAgAAAAABSAQAAAgAAAAAAAIAAAAAAWAEAAAMAAAABAACAAAAAAFwBAAACAAAAAQAAgAAAAABiAQAAAwAAAAIAAIAAAAAAZgEAAAIAAAACAACAAAAAAGwBAAABAAAADAAAAAAAAABwAQAAAQAAABAAAAAAAAAAgAEAAAEAAAAAAAAAAAAAAIQBAAABAAAABAAAAAAAAACMAQAAAQAAAAgAAAAAAAAAc3FfY2F0AHNxX251bQBzcV90ZXh0AGF1dGhvcj1CcmFuZG9uCk9QMVRcAQAA5YQAAMJmAq0=' },
    { prefix: 'PD94bWwgdmVyc2lvbj0iMS4wIiBlbmNvZGluZz0idXRmLTgiPz4KPHN2ZyB2ZXJzaW9uPSIxLjEiIHhtbG5zPSJodHRwOi8vd3d3LnczLm9yZy8yMDAwL3N2ZyIgd2lkdGg9IjMyMHB4IiBoZWlnaHQ9IjE2MHB4IiB2aWV3Qm94PSIwIDAgMzIwIDE2MCI+CjwhLS0gamF6emJhbmQgc2NyZWVuOiBldmVyeXRoaW5nIGlzIGRyYXduIGJ5IHRoZSBjb2RlIChzdHJva2UgdGV4dCk7IHRoaXMgZnJhbWUgb25seSBob2xkcyB0aGUgY2FudmFzIC0tPgo8bGluZSBmaWxsPSJub25lIiBzdHJva2U9IiMwMDAwMDAiIHN0cm9rZS13aWR0aD0iMSIgeDE9IjAiIHkxPSIxNTkiIHgyPSIxIiB5Mj0iMTU5Ii8+Cjwvc3ZnPgoAAAAAT1AxUAEAAAABAAAAAQAAAGpic29uZ3MAAAAAAAAAAABEAgEAAAAAAIABAABsAQAAAAAAAAAAAAAAAAAAAAAAAAIAAAAjAAAAAwAAABAAAAAQAAAAEAAAABAAAADtBWcBSuGjAWZuCuHItGIASuGjAQrhkLRiADgwQOEAAADhfAGwsSDhAARwsUDhAQAA4bQBMLFN4QAAIOFmBvCwIuEAYCHhAEAHMA3hgAEA44EAKKIADGEcdjAoouZkCDAKYAYwAONxACmiCQxC4QEAQeEBAALhpAEB4awBCgcA418AKKIADFUcQOEAAEXhAAAA4XQBBeF4AbCxIOEACHCxNrHwsILhAOAh4QBABzAA41EAQOEBACbhAAQA4dABGmC1sXaxMLH2sHpPIeEAQAcwAONAAEDhAQAA4fwBOmC1sXaxMLH2sHJPIeEAQAcwAOMxAEDhAQAA4SACCmC1sXaxMLH2sAcwik8h4QBAAOMiAKZtJwGtBRAAdjDmZEHhAQAB4cgBBjAA4wsAKKIADK0XReEAAAXheAEFMK8vCeEAAEnhAA5RAAnhAAFJ4QAOUQAJ4QACSeEADlEAAAAMAAAAEAAAAADtlf9vcXP//////wAAAAAEAAAAysLTxwgAAABKQkpTT05HMQAAAAAAAAAAAAAAAA==',
      gap: 65536, fields: 832, text: 844, binOff: 348, mem: 66116,
      suffix: 'IFNPTkcAAAAgU09OR1MAAEpBWlogQkFORCBTT05HQk9PSwAARU1QVFkAAABTRU5UIEJZIFVTQiBGUk9NIFRIRSBKQVpaIEJBTkQgQ09NUEFOSU9OAAAAAFRISVMgRlggRE9FUyBOT1RISU5HIFRPIFRIRSBTT1VORAAAAFBMQVkgV0lUSCBKQVpaQkFORCBBUyBUSEUgTUFTVEVSIEZYAC4AAAACAAAAfAEAAAAAAAAyAAAAAwAAAHwBAAAAAAAAPgAAAAIAAAC0AQEAAAAAAEIAAAADAAAAtAEBAAAAAABIAAAAAgAAAIABAAAAAAAAXAAAAAMAAACAAQAAAAAAAH4AAAACAAAApAEBAAAAAACCAAAAAgAAAKwBAQAAAAAAhgAAAAMAAACkAQEAAAAAAIoAAAADAAAArAEBAAAAAACaAAAAAgAAAHQBAAAAAAAAngAAAAIAAAB4AQAAAAAAAKIAAAADAAAAdAEAAAAAAACmAAAAAwAAAHgBAAAAAAAAxAAAAAIAAADQAQEAAAAAAMwAAAADAAAA0AEBAAAAAADmAAAAAgAAAPwBAQAAAAAA6gAAAAMAAAD8AQEAAAAAAAQBAAACAAAAIAIBAAAAAAAIAQAAAwAAACACAQAAAAAALgEAAAIAAADIAQEAAAAAADIBAAADAAAAyAEBAAAAAABCAQAAAgAAAHgBAAAAAAAARgEAAAMAAAB4AQAAAAAAAE4BAAADAAAAAAAAgAAAAABSAQAAAgAAAAAAAIAAAAAAWAEAAAMAAAABAACAAAAAAFwBAAACAAAAAQAAgAAAAABiAQAAAwAAAAIAAIAAAAAAZgEAAAIAAAACAACAAAAAAGwBAAABAAAADAAAAAAAAABwAQAAAQAAABAAAAAAAAAAgAEAAAEAAAAAAAAAAAAAAIQBAAABAAAABAAAAAAAAACMAQAAAQAAAAgAAAAAAAAAc3FfY2F0AHNxX251bQBzcV90ZXh0AGF1dGhvcj1CcmFuZG9uCk9QMVRcAQAA5QQBALMEUoo=' },
    { prefix: 'PD94bWwgdmVyc2lvbj0iMS4wIiBlbmNvZGluZz0idXRmLTgiPz4KPHN2ZyB2ZXJzaW9uPSIxLjEiIHhtbG5zPSJodHRwOi8vd3d3LnczLm9yZy8yMDAwL3N2ZyIgd2lkdGg9IjMyMHB4IiBoZWlnaHQ9IjE2MHB4IiB2aWV3Qm94PSIwIDAgMzIwIDE2MCI+CjwhLS0gamF6emJhbmQgc2NyZWVuOiBldmVyeXRoaW5nIGlzIGRyYXduIGJ5IHRoZSBjb2RlIChzdHJva2UgdGV4dCk7IHRoaXMgZnJhbWUgb25seSBob2xkcyB0aGUgY2FudmFzIC0tPgo8bGluZSBmaWxsPSJub25lIiBzdHJva2U9IiMwMDAwMDAiIHN0cm9rZS13aWR0aD0iMSIgeDE9IjAiIHkxPSIxNTkiIHgyPSIxIiB5Mj0iMTU5Ii8+Cjwvc3ZnPgoAAAAAT1AxUAEAAAABAAAAAQAAAGpic29uZ3MAAAAAAAAAAABEggEAAAAAAIABAABsAQAAAAAAAAAAAAAAAAAAAAAAAAIAAAAjAAAAAwAAABAAAAAQAAAAEAAAABAAAADtBWcBSuGjAWZuCuHItGIASuGjAQrhkLRiADgwQOEAAADhfAGwsSDhAARwsUDhAQAA4bSBMLFN4QAAIOFmBvCwIuEAYCHhAEAHMA3hgAEA44EAKKIADGEcdjAoouZkCDAKYAYwAONxACmiCQxC4QEAQeEBAALhpIEB4ayBCgcA418AKKIADFUcQOEAAEXhAAAA4XQBBeF4AbCxIOEACHCxNrHwsILhAOAh4QBABzAA41EAQOEBACbhAAQA4dCBGmC1sXaxMLH2sHpPIeEAQAcwAONAAEDhAQAA4fyBOmC1sXaxMLH2sHJPIeEAQAcwAOMxAEDhAQAA4SCCCmC1sXaxMLH2sAcwik8h4QBAAOMiAKZtJwGtBRAAdjDmZEHhAQAB4ciBBjAA4wsAKKIADK0XReEAAAXheAEFMK8vCeEAAEnhAA5RAAnhAAFJ4QAOUQAJ4QACSeEADlEAAAAMAAAAEAAAAADtlf9vcXP//////wAAAAAEAAAAysLTxwgAAABKQkpTT05HMQAAAAAAAAAAAAAAAA==',
      gap: 98304, fields: 832, text: 844, binOff: 348, mem: 98884,
      suffix: 'IFNPTkcAAAAgU09OR1MAAEpBWlogQkFORCBTT05HQk9PSwAARU1QVFkAAABTRU5UIEJZIFVTQiBGUk9NIFRIRSBKQVpaIEJBTkQgQ09NUEFOSU9OAAAAAFRISVMgRlggRE9FUyBOT1RISU5HIFRPIFRIRSBTT1VORAAAAFBMQVkgV0lUSCBKQVpaQkFORCBBUyBUSEUgTUFTVEVSIEZYAC4AAAACAAAAfAEAAAAAAAAyAAAAAwAAAHwBAAAAAAAAPgAAAAIAAAC0gQEAAAAAAEIAAAADAAAAtIEBAAAAAABIAAAAAgAAAIABAAAAAAAAXAAAAAMAAACAAQAAAAAAAH4AAAACAAAApIEBAAAAAACCAAAAAgAAAKyBAQAAAAAAhgAAAAMAAACkgQEAAAAAAIoAAAADAAAArIEBAAAAAACaAAAAAgAAAHQBAAAAAAAAngAAAAIAAAB4AQAAAAAAAKIAAAADAAAAdAEAAAAAAACmAAAAAwAAAHgBAAAAAAAAxAAAAAIAAADQgQEAAAAAAMwAAAADAAAA0IEBAAAAAADmAAAAAgAAAPyBAQAAAAAA6gAAAAMAAAD8gQEAAAAAAAQBAAACAAAAIIIBAAAAAAAIAQAAAwAAACCCAQAAAAAALgEAAAIAAADIgQEAAAAAADIBAAADAAAAyIEBAAAAAABCAQAAAgAAAHgBAAAAAAAARgEAAAMAAAB4AQAAAAAAAE4BAAADAAAAAAAAgAAAAABSAQAAAgAAAAAAAIAAAAAAWAEAAAMAAAABAACAAAAAAFwBAAACAAAAAQAAgAAAAABiAQAAAwAAAAIAAIAAAAAAZgEAAAIAAAACAACAAAAAAGwBAAABAAAADAAAAAAAAABwAQAAAQAAABAAAAAAAAAAgAEAAAEAAAAAAAAAAAAAAIQBAAABAAAABAAAAAAAAACMAQAAAQAAAAgAAAAAAAAAc3FfY2F0AHNxX251bQBzcV90ZXh0AGF1dGhvcj1CcmFuZG9uCk9QMVRcAQAA5YQBAF1W1VM=' }];
  /* SONGS_TEMPLATE end */
  /* ---- Jazzbook lead sheets (github.com/MrHowelliii/jazzbook, leads/*.json) -> a song with a chord chart and a melody.
   * The form is unrolled the way jazzbook's app/songform.js does it (repeats, endings, D.S. / D.C., Coda, Fine), so the
   * chart's bars and the melody's bars are the same bars. The melody goes in field 7 of the songbook line (see
   * MEL in plugins/jazzband/jazzband.c): times in 12ths of a quarter as written; per note a {rest, length} pair from
   * MEL_PAIR (or two varints), then the pitch step from the last note, zigzag (or the MIDI note - 32). */
  const MEL_B64 = 'ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_';
  const MEL_PAIR = [[0, 6], [0, 12], [0, 24], [0, 8], [0, 18], [0, 36], [0, 48], [0, 3], [0, 9], [0, 4], [0, 30], [6, 6], [12, 12], [0, 54], [0, 60], [0, 42], [12, 6], [0, 2], [0, 72], [6, 12], [6, 18], [18, 6], [0, 16], [9, 3], [12, 24], [0, 84], [0, 96], [24, 12], [0, 78], [24, 6], [0, 1], [18, 12], [12, 18], [12, 9], [0, 15], [0, 66], [0, 28], [36, 12], [30, 6], [18, 18], [0, 32], [0, 90], [0, 21], [0, 33], [36, 6], [0, 10], [24, 36], [12, 8], [42, 6], [6, 24], [24, 18], [0, 14], [48, 12], [8, 8], [0, 27], [48, 6], [0, 22], [12, 48], [24, 24], [4, 4], [48, 24], [24, 8], [0, 13]];   /* keep in step with MEL_PAIR in jazzband.c */
  const MEL_PAIR_AT = new Map(MEL_PAIR.map((p, i) => [p[0] + ',' + p[1], i]));
  function melVint(v) { let s = ''; do { let c = v & 31; v = Math.floor(v / 32); if (v) c |= 32; s += MEL_B64[c]; } while (v); return s; }
  function encodeMelody(notes, pickup) {                  /* notes: [{a, d, p}] in 12ths, sorted, no overlaps */
    let s = melVint(pickup), end = -pickup, last = 60;
    for (const x of notes) {
      const rest = x.a - end, i = MEL_PAIR_AT.get(rest + ',' + x.d);
      s += i !== undefined ? MEL_B64[i] : MEL_B64[63] + melVint(rest) + melVint(x.d);
      const step = x.p - last, z = step < 0 ? -2 * step - 1 : 2 * step;
      s += z < 63 ? MEL_B64[z] : MEL_B64[63] + MEL_B64[Math.min(63, Math.max(0, x.p - 32))];
      end = x.a + x.d; last = z < 63 ? x.p : Math.min(95, Math.max(32, x.p));
    }
    return s;
  }
  function decodeMelody(s) {                              /* for tests and the preview: the inverse of encodeMelody */
    let i = 0; const dig = () => { const c = MEL_B64.indexOf(s[i++]); if (c < 0) throw Error('bad melody'); return c; };
    const vint = () => { let v = 0, sh = 0, c; do { c = dig(); v += (c & 31) * 2 ** sh; sh += 5; } while (c & 32); return v; };
    const pickup = vint(), out = []; let end = -pickup, last = 60;
    while (i < s.length) {
      const g = dig(), [rest, d] = g < 63 ? MEL_PAIR[g] : [vint(), vint()];
      const c = dig(), p = c < 63 ? last + (c & 1 ? -(c + 1) / 2 : c / 2) : dig() + 32;
      out.push({ a: end + rest, d, p }); end += rest + d; last = p;
    }
    return { pickup, notes: out };
  }
  function leadUnroll(bars) {                             /* jazzbook app/songform.js unroll(): bar indices in play order */
    const n = bars.length, signs = b => (b && b.sg) || [];
    const dsAt = bars.findIndex(b => b.ds || b.dc), segno = bars.findIndex(b => signs(b).includes('segno'));
    const codaBars = bars.map((b, i) => signs(b).includes('coda') ? i : -1).filter(i => i >= 0), fineAt = bars.findIndex(b => b.fn);
    let mode = dsAt >= 0 ? (bars[dsAt].ds || bars[dsAt].dc) : null;
    if (mode === 'end') mode = codaBars.length ? 'coda' : fineAt >= 0 ? 'fine' : 'end';
    const toCoda = codaBars.length && codaBars[0] < dsAt ? codaBars[0] : -1;
    let codaStart = codaBars.filter(i => i > dsAt)[0]; if (codaStart === undefined) codaStart = dsAt + 1;
    const lastEnding = new Array(n).fill(0);
    for (let i = 0; i < n;) {
      if (!bars[i].e) { i++; continue; }
      let j = i, mx = 0; while (j < n && bars[j].e) { mx = Math.max(mx, ...bars[j].e); j++; }
      for (let k = i; k < j; k++) lastEnding[k] = mx; i = j;
    }
    const out = [], taken = new Map(); let i = 0, pass = 1, repStart = 0, jumped = false;
    while (i < n && out.length < 2000) {
      const b = bars[i];
      if (b.rs && i !== repStart) { repStart = i; pass = 1; }
      if (b.e && !b.e.includes(jumped ? lastEnding[i] : pass)) { i++; continue; }
      out.push(i);
      if (jumped && mode === 'coda' && i === toCoda && codaStart < n) { i = codaStart; continue; }
      if (jumped && mode === 'fine' && b.fn) break;
      if (b.re && !jumped) { const t = taken.get(i) || 0; if (t + 1 < Math.max(2, lastEnding[i])) { taken.set(i, t + 1); pass++; i = repStart; continue; } }
      if (i === dsAt && !jumped) { jumped = true; i = b.ds ? Math.max(0, segno) : 0; continue; }
      i++;
    }
    return out;
  }
  const LEAD_ROOTS = ['C', 'Db', 'D', 'Eb', 'E', 'F', 'Gb', 'G', 'Ab', 'A', 'Bb', 'B'], LEAD_PCS = { C: 0, D: 2, E: 4, F: 5, G: 7, A: 9, B: 11 };
  function leadChord(c) {                                 /* [beat, printed symbol, iReal-style token] -> the chart's token:
                                                           * the root with flats, the quality, a dominant's colours */
    const tok = c[2], sym = String(c[1] || '');
    if (!tok || !(tok[0] in LEAD_PCS)) return null;
    let pc = LEAD_PCS[tok[0]], i = 1;
    if (tok[i] === 'b') { pc--; i++; } else if (tok[i] === '#') { pc++; i++; }
    const sl = tok.indexOf('/'); let q = tok.slice(i, sl < 0 ? undefined : sl).replace(/[;|\s%*]/g, '');
    if (q[0] === '7') {                                    /* the plugin reads b9 #9 #11 b13 sus alt + after a 7 */
      const tail = sym.replace(/^[A-G][b#]?/, '').split('/')[0];
      for (const x of ['b9', '#9', '#11', 'b13', 'sus', 'alt']) if (tail.includes(x) && !q.includes(x)) q += x;
      if (/\+|#5|aug/.test(tail) && !q.includes('+')) q += '+';
    }
    return { pc: (pc + 12) % 12, tok: LEAD_ROOTS[(pc + 12) % 12] + q, q };
  }
  function leadShift(c, tr) { return !c || !tr ? c : { ...c, pc: (c.pc + tr) % 12, tok: LEAD_ROOTS[(c.pc + tr) % 12] + c.q }; }
  const MAX_BARS = 128;                                   /* JB_MAXBARS: the plugin keeps this many */
  /* opts (all optional): transpose (semitones: chart, key and melody move together), tempo (BPM), feel (0 swing,
   * 1 ballad, 2 bossa nova) — e.g. what a play-along remembers for the tune */
  function leadToSong(lead, opts = {}) {
    const tr = ((Math.round(Number(opts.transpose) || 0) % 12) + 12) % 12;
    const pick = lead.pickup ? lead.bars[0] : null, body = lead.pickup ? lead.bars.slice(1) : lead.bars.slice();
    const meter = lead.time || [4, 4], beats = meter[0] * 4 / (meter[1] || 4) === 3 ? 3 : 4, barU = beats * 12;
    const form = leadUnroll(body).slice(0, MAX_BARS);
    let cur = null;
    const perBeat = body.map(b => { const out = []; for (let k = 0; k < beats; k++) {
      for (const c of b.c || []) { const bt = Math.floor(c[0] / 48); if (bt === k || (k === beats - 1 && bt > k)) { const x = leadShift(leadChord(c), tr); if (x) cur = x; } }
      out.push(cur); } return out; });
    const first = perBeat.flat().find(Boolean) || leadShift({ pc: 0, tok: 'C6', q: '6' }, tr);
    const section = new Array(body.length).fill(0); let letter = 65;
    body.forEach((b, i) => { if (b.e && i > 0) return; if (i === 0 || b.rs || body[i - 1].db || (b.sg && b.sg.length)) { section[i] = letter; letter = Math.min(letter + 1, 90); } });
    const bars = form.map((src, j) => {
      const bt = perBeat[src].map(x => (x || first).tok);
      const toks = bt.every(x => x === bt[0]) ? [bt[0]] : beats === 4 && bt[0] === bt[1] && bt[2] === bt[3] ? [bt[0], bt[2]]
                 : beats === 3 && bt[0] === bt[1] ? [bt[0], bt[2]] : bt;
      return (section[src] && (j === 0 || form[j - 1] !== src - 1) ? `*${String.fromCharCode(section[src])} ` : '') + toks.join(' ');
    });
    for (let j = bars.length - 1; j > 0; j--) if (bars[j] === bars[j - 1] && bars[j][0] !== '*') bars[j] = '%';
    const chart = (beats === 3 ? 'T34 ' : '') + bars.join(' | ') + ' |';
    /* the melody as written, ties joined, overlaps trimmed, 48ths -> 12ths */
    const notes = []; let tie = null;
    const add = (a48, d48, raw) => {
      if (!raw) { tie = null; return; }
      const p = raw & 127, a = Math.round(a48 / 4), end = Math.round((a48 + d48) / 4);
      if (raw >= 128 && tie && tie.p === (p + tr > 108 ? p + tr - 12 : p + tr)) { tie.d = Math.max(1, end - tie.a); return; }
      const prev = notes[notes.length - 1];
      if (prev && a <= prev.a) return;                    /* two notes at once: the first */
      if (prev && prev.a + prev.d > a) prev.d = a - prev.a;
      if (end <= a) return;
      tie = { a, d: end - a, p: p + tr > 108 ? p + tr - 12 : p + tr }; notes.push(tie);
    };
    let pickup = 0;
    if (pick && pick.n) {
      const len = pick.n.reduce((s, _, k) => k % 3 === 0 ? Math.max(s, pick.n[k] + pick.n[k + 1]) : s, 0);
      pickup = Math.min(barU, Math.round(len / 4));
      for (let k = 0; k < pick.n.length; k += 3) add(pick.n[k] - len, pick.n[k + 1], pick.n[k + 2]);
    }
    form.forEach((src, j) => { const n = body[src].n || []; for (let k = 0; k < n.length; k += 3) add(j * barU * 4 + n[k], n[k + 1], n[k + 2]); });
    const kept = notes.filter(x => x.a >= -pickup && x.d > 0).slice(0, 640);
    /* key: the signature's major key, or its relative minor when the tune ends there on a minor chord */
    const tonic = ((((lead.key || 0) * 7) % 12 + 12) % 12 + tr) % 12, rel = (tonic + 9) % 12;
    const tail = form.slice(-2).flatMap(src => perBeat[src]).filter(Boolean), last = tail[tail.length - 1] || first;
    const minor = tail.some(c => c.pc === rel && /^-/.test(c.q)) || (last.pc === rel && !/^\^/.test(last.q));
    const t0 = Number(opts.tempo) || Number(lead.tempo), tempo = t0 >= 40 && t0 <= 320 ? Math.round(t0) : 140;
    const f0 = opts.feel ?? lead.feel, feel = f0 === 1 ? 1 : [2, 6, 7].includes(f0) ? 2 : 0;   /* samba, even 8ths: the bossa's straight 8ths */
    return { title: lead.title, composer: lead.composer || '', key: minor ? (tonic + 9) % 12 : tonic, minor, chart, tempo,
      style: feel, ...(kept.length ? { melody: encodeMelody(kept, pickup) } : {}), source: lead.id || lead.book || 'jazzbook', op1: false,
      warnings: lead.problems && lead.problems.length ? [`${lead.problems.length} bars may be misread`] : [] };
  }
  /* the songbook text, the same as the companion page's songbookText (Jazz Band.html; tests/melody.test.cjs keeps the
   * two equal): "TITLE;key;minor;feel;chart;tempo[;original tempo[;melody]]" a song, then "@SET|i j k" lines.
   * songs: [{title, key, minor, ballad (0/1/2 or bool), chart, tempo, practice?, melody?}], sets: [{name, items}] */
  function bookTitle(t) { return String(t).toUpperCase().replace(/[^A-Z0-9 #/+\-.:]/g, '').replace(/\s+/g, ' ').trim().slice(0, 40) || 'UNTITLED'; }
  function bookSetName(t, i) { return String(t).toUpperCase().replace(/[^A-Z0-9 #/+\-.:]/g, '').replace(/\s+/g, ' ').trim().slice(0, 24) || `SET ${i + 1}`; }
  function bookTempos(s) {
    const t = Math.min(320, Math.max(40, Math.round(Number(s.tempo) || 140))), p = Math.round(Number(s.practice));
    return Number.isFinite(p) && p >= 40 && p <= 320 && p !== t ? [p, t] : [t];
  }
  function songbookText(songs, sets = []) {
    const lines = sets.filter(x => x.items.length).slice(0, 16).map((x, i) => `@${bookSetName(x.name, i)}|${x.items.join(' ')}\n`).join('');
    return songs.map(s => {
      const mel = typeof s.melody === 'string' && /^[A-Za-z0-9_-]+$/.test(s.melody) ? s.melody : '', tempos = bookTempos(s);
      return [bookTitle(s.title), ((s.key % 12) + 12) % 12, s.minor ? 1 : 0, s.ballad === 2 ? 2 : s.ballad ? 1 : 0,
        String(s.chart).replace(/[\r\n;]+/g, ' ').replace(/\s+/g, ' ').trim(), ...tempos,
        ...(mel ? [...(tempos.length < 2 ? [tempos[0]] : []), mel] : [])].join(';');
    }).join('\n') + '\n' + lines;
  }
  const USB_BOOK_MAX = 98304;
  /* songs (as leadToSong / the library makes them) -> the jbsongs.op1p file to send, and its size */
  function buildUsbSongbook(songs, sets = []) {
    if (!songs.length || songs.length > 127) throw Error('A songbook holds 1–127 songs');
    const text = new TextEncoder().encode(songbookText(songs.map(s => ({ ...s, ballad: s.ballad ?? s.style })), sets));
    if (text.length > USB_BOOK_MAX) throw Error(`The songbook is ${text.length.toLocaleString()} bytes; the OP-1 takes ${USB_BOOK_MAX.toLocaleString()}. Melodies take room: remove some songs.`);
    return { file: buildSongsPlugin(text, songs.length), bytes: text.length, capacity: USB_BOOK_MAX, count: songs.length, melodies: songs.filter(s => s.melody).length };
  }
  function fnv1a(bytes) { let h = 0x811c9dc5; for (const b of bytes) h = Math.imul(h ^ b, 16777619) >>> 0; return h >>> 0; }
  function b64(s) {
    if (typeof atob === 'function') return Uint8Array.from(atob(s), c => c.charCodeAt(0));
    return Uint8Array.from(Buffer.from(s, 'base64'));
  }
  /* the smallest songbook template that holds `bytes` of text (each is jbsongs compiled with that JBS_MAX) */
  function songsTemplate(bytes) { return SONGS_TEMPLATES.find(t => t.gap >= bytes) || null; }
  const SONGS_MAX = SONGS_TEMPLATES.length ? SONGS_TEMPLATES[SONGS_TEMPLATES.length - 1].gap : 0;
  function buildSongsPlugin(text, count) {
    if (!SONGS_TEMPLATES.length) throw Error('This companion build has no songbook template');
    if (!(text instanceof Uint8Array) || !text.length || text.length > SONGS_MAX) throw Error(`Songbook must be 1–${SONGS_MAX} bytes (${text ? text.length : 0})`);
    if (!Number.isInteger(count) || count < 1 || count > 127) throw Error('Songbook must hold 1–127 songs');
    const t = songsTemplate(text.length);
    const pre = b64(t.prefix), suf = b64(t.suffix), out = new Uint8Array(pre.length + t.gap + suf.length);
    out.set(pre, 0); out.set(text, pre.length); out.set(suf, pre.length + t.gap);
    const d = new DataView(out.buffer);
    if (d.getUint32(t.fields - 8, true) !== 0x534A424A || d.getUint32(t.fields - 4, true) !== 0x31474E4F) throw Error('Songbook template damaged');
    d.setUint32(t.fields, text.length, true); d.setUint32(t.fields + 4, fnv1a(text), true); d.setUint32(t.fields + 8, count, true);
    const tail = out.length - 16, binOff = d.getUint32(tail + 4, true), binLen = d.getUint32(tail + 8, true);
    if (binOff !== t.binOff || binOff + binLen !== tail) throw Error('Songbook template damaged');
    d.setUint32(tail + 12, crc32(out.subarray(binOff, tail)), true);
    validatePlugin(out);
    return out;
  }
  function validateSongs(value, parseChart) {
    if (!Array.isArray(value) || !value.length || value.length > 2000) throw Error('Library must contain 1–2000 songs');
    return value.map((s, i) => {
      if (!s || typeof s.title !== 'string' || !s.title.trim() || typeof s.chart !== 'string' || s.chart.length > 65536 || !parseChart(s.chart, 0).length) throw Error(`Song ${i + 1}: missing title or valid chart`);
      const tempo = Number(s.tempo ?? 140);
      if (!Number.isFinite(tempo) || tempo < 40 || tempo > 320) throw Error(`Song ${i + 1}: tempo must be 40–320`);
      if (s.key !== undefined && (!Number.isInteger(s.key) || s.key < 0 || s.key > 11)) throw Error(`Song ${i + 1}: invalid key`);
      const practice = Number(s.practice);                 // practice tempo (optional): the OP-1 plays it, the original stays visible
      return { title: s.title.trim().slice(0, 200), chart: s.chart, composer: String(s.composer || '').slice(0, 200),
        tempo, ...(Number.isFinite(practice) && practice >= 40 && practice <= 320 && Math.round(practice) !== Math.round(tempo) ? { practice: Math.round(practice) } : {}), style: s.style === 1 || s.style === 2 ? s.style : 0,
        ...(typeof s.melody === 'string' && s.melody.length <= 8192 && /^[A-Za-z0-9_-]+$/.test(s.melody) ? { melody: s.melody } : {}), ...(s.key === undefined ? {} : { key: s.key }), minor: !!s.minor,
        op1: s.op1 !== false, warnings: Array.isArray(s.warnings) ? s.warnings.map(String).slice(0, 100) : [] };
    });
  }
  /* set lists in a backup: [{name, songs: [index into the backup's songs]}] (16 at most, organisation only) */
  function validateSets(value, count) {
    if (value === undefined) return [];
    if (!Array.isArray(value)) throw Error('Set lists must be a list');
    return value.slice(0, 16).filter(x => x && typeof x.name === 'string' && x.name.trim() && Array.isArray(x.songs)).map(x => ({
      name: x.name.trim().slice(0, 60), songs: x.songs.filter(i => Number.isInteger(i) && i >= 0 && i < count).slice(0, 127) }));
  }
  function readLibrary(source, opd, parseChart) {
    if (source.trim().startsWith('{') || source.trim().startsWith('[')) {
      let value = JSON.parse(source);
      if (Array.isArray(value) && value.length && value.every(x => x && Array.isArray(x.bars) && typeof x.title === 'string' && x.chart === undefined)) {
        const songs = [], errors = [];                    /* Jazzbook lead sheets (leads/*.json) */
        for (const lead of value.slice(0, 2000)) { try { if (lead.bars.length) songs.push(leadToSong(lead)); } catch (e) { errors.push(`${lead.title}: ${e.message}`); } }
        value = songs; if (!songs.length) throw Error('No usable lead sheets: ' + errors.slice(0, 3).join('; '));
        return { songs: validateSongs(songs, parseChart), errors, playlist: '', sets: [] };
      }
      if (!Array.isArray(value) && (value.format !== 'jazzband-library' || value.version !== 1)) throw Error('Unsupported Jazz Band library version');
      const songs = validateSongs(Array.isArray(value) ? value : value.songs, parseChart);
      return { songs, errors: [], playlist: '', sets: validateSets(Array.isArray(value) ? [] : value.sets, songs.length) };
    }
    const r = opd.parseIReal(source);
    return { ...r, songs: validateSongs(r.songs.map(s => ({ ...s, style: s.ballad ? 1 : 0 })), parseChart) };
  }
  function mergeSongs(current, incoming) {
    const key = s => s.title.trim().toLowerCase() + '\0' + s.chart.replace(/\s+/g, ' ').trim();
    const seen = new Set(current.map(key)), songs = current.slice(); let added = 0;
    for (const s of incoming) if (!seen.has(key(s))) { seen.add(key(s)); songs.push(s); added++; }
    if (songs.length > 2000) throw Error('Library exceeds 2000 songs');
    return { songs, added, duplicates: incoming.length - added };
  }
  /* DATA payload per message. The OP-1 drops any USB-MIDI transfer from macOS longer than about 128 bytes
   * (measured with op1mac.py probe: 64 data bytes get through, 96 do not), and two messages in flight get
   * merged into one transfer. So: 64 bytes (87 SysEx bytes, 116 USB bytes) and one message at a time. */
  const DATA_CHUNK = 64, TRIES = 3;
  class Updater {
    constructor(input, output, status = () => {}, timeout = 2500, options = {}) {
      this.input = input; this.output = output; this.status = status; this.timeout = timeout;
      this.chunk = Math.max(1, Math.min(192, options.chunk || DATA_CHUNK)); this.tries = options.tries || TRIES;
      this.seq = 0; this.pending = null; this.cancelled = false; this.busy = false; this.buf = [];
      this.receive = event => {
        /* macOS can hand a reply over in pieces: collect bytes and cut out whole F0 ... F7 messages */
        for (const b of event.data) if (b < 0xf8) this.buf.push(b);
        for (;;) {
          const i = this.buf.indexOf(0xf0); if (i < 0) { this.buf.length = 0; return; }
          const j = this.buf.indexOf(0xf7, i); if (j < 0) { if (i) this.buf.splice(0, i); return; }
          const m = Uint8Array.from(this.buf.splice(0, j + 1).slice(i));
          const r = reply(m), p = this.pending;
          if (r && p && r.cmd === p.cmd && r.seq === p.seq) { clearTimeout(p.timer); this.pending = null; p.resolve(r); }
        }
      };
      input.addEventListener('midimessage', this.receive);
    }
    close() { this.input.removeEventListener('midimessage', this.receive); if (this.pending) { clearTimeout(this.pending.timer); this.pending.reject(Error('MIDI connection closed')); this.pending = null; } }
    async ask(cmd, payload = new Uint8Array()) {
      if (this.pending) throw Error('Another MIDI request is still active');
      const seq = this.seq = (this.seq + 1) & 0x3fff;
      return new Promise((resolve, reject) => {
        const timer = setTimeout(() => { this.pending = null; const e = Error('No reply from OP1r. Check ports, USB connection, and update support.'); e.timeout = true; reject(e); }, this.timeout);
        this.pending = { cmd, seq, resolve, reject, timer };
        try { this.output.send(message(cmd, seq, payload)); } catch (e) { clearTimeout(timer); this.pending = null; reject(e); }
      });
    }
    /* for requests that are safe to repeat (HELLO, IDENT, ABORT, DATA): resend after a lost message or reply */
    async askRetry(cmd, payload) {
      for (let k = 1; ; k++) {
        try { return await this.ask(cmd, payload); }
        catch (e) { if (!e.timeout || k >= this.tries || this.cancelled) throw e; }
      }
    }
    check(r, command) { if (r.status !== 0) throw Error(`${command} refused by OP1r (status ${r.status})`); return r; }
    async identify() {
      const r = this.check(await this.askRetry(1), 'Connect');
      if (r.data.length < 4) throw Error('Incomplete OP1r handshake');
      const protocol = new DataView(r.data.buffer, r.data.byteOffset, r.data.byteLength).getUint32(0, true);
      if (protocol < 3) throw Error('This updater needs OP1r update protocol 3 or newer. Use the OP1r installer to update the base once.');
      const id = this.check(await this.askRetry(8), 'Identify');
      return { protocol, version: decoder.decode(id.data).replace(/\0/g, '') };
    }
    cancel() { this.cancelled = true; }
    async install(bytes) { return this.installMany([bytes]); }
    /* the plugin files on the OP-1: [{name, size}] (update protocol LIST, one index at a time) */
    async listPlugins() {
      if (this.busy) throw Error('An update is already running');
      this.busy = true;
      try {
        await this.identify();
        const out = [];
        for (let i = 0; i < 200; i++) {
          const r = await this.askRetry(10, Uint8Array.of(i & 255, i >> 8));
          if (r.status === 10) break;                                           /* no file at this index: the end */
          this.check(r, 'List plugins');
          const size = new DataView(r.data.buffer, r.data.byteOffset, r.data.byteLength).getUint32(0, true);
          const file = decoder.decode(r.data.subarray(4)).replace(/\0.*$/, '');
          if (/\.op1p$/.test(file)) out.push({ name: file.replace(/\.op1p$/, ''), size });
        }
        return out;
      } finally { this.busy = false; }
    }
    /* remove plugin files: staged deletes, then T1 on the OP-1 applies them and restarts it */
    async removePlugins(names) {
      if (!names.length) throw Error('Nothing to remove');
      for (const n of names) if (!validatePluginName(n) || n === 'jazzband') throw Error(`Cannot remove ${n}`);
      if (this.busy) throw Error('An update is already running');
      this.busy = true; this.cancelled = false; let staging = false, committing = false;
      const checkCancel = () => { if (this.cancelled) throw Error('Update cancelled'); };
      try {
        await this.identify(); checkCancel();
        this.check(await this.askRetry(6), 'Clear staging'); staging = true;
        for (const n of names) { checkCancel(); this.check(await this.ask(9, text.encode(`plugins/${n}.op1p\0`)), `Remove ${n}`); }
        this.status(`${names.length} ${names.length === 1 ? 'plugin' : 'plugins'} marked for removal. On the OP-1 press T1 to remove ${names.length === 1 ? 'it' : 'them'} and restart, or T2 to cancel.`);
        const deadline = Date.now() + 120000;
        while (Date.now() < deadline) {
          checkCancel(); committing = true;
          const r = await this.ask(5); committing = false;
          if (r.status === 0) { staging = false; this.status(`Removed ${names.join(', ')}. The OP-1 is restarting; the freed memory goes to the plugins that are left.`); return; }
          if (r.status === 2) throw Error('Removal cancelled on the OP-1');
          if (r.status !== 9) this.check(r, 'Apply removal');
          await new Promise(resolve => setTimeout(resolve, 300));
        }
        throw Error('Timed out waiting for confirmation on the OP-1');
      } catch (e) {
        if (staging && !committing) { try { await this.askRetry(6); } catch (_) {} }
        if (committing) throw Error('Connection lost while applying the removal. Its outcome is unknown; check the OP-1 before retrying.');
        throw e;
      } finally { this.busy = false; }
    }
    /* one update session: every file staged, then a single T1 on the OP-1 installs them all and restarts it */
    /* options.any: accept any valid op1r plugin, not only Jazz Band's own */
    async installMany(files, options = {}) {
      if (!files.length) throw Error('Nothing to send');
      const names = files.map(b => (options.any ? validateAnyPlugin : validatePlugin)(b).name);
      if (new Set(names).size !== names.length) throw Error('The same plugin was chosen twice');
      const what = names.length === 1 ? names[0] : 'packs';
      const label = what === 'jbsongs' ? 'songbook' : what === 'jazzband' ? 'Jazz Band plugin' : names.every(n => SOUND_PACKS.includes(n)) ? (names.length > 1 ? 'sound packs' : 'sound pack') : names.length > 1 ? 'plugins' : `plugin ${names[0]}`;
      if (this.busy) throw Error('An update is already running');
      this.busy = true; this.cancelled = false; let staging = false, committing = false;
      const checkCancel = () => { if (this.cancelled) throw Error('Update cancelled'); };
      const total = files.reduce((n, b) => n + b.length, 0);
      try {
        await this.identify(); checkCancel();
        this.check(await this.askRetry(6), 'Clear staging'); staging = true;
        const started = Date.now(); let done = 0;
        for (let f = 0; f < files.length; f++) {
          const bytes = files[f]; let resyncs = 0;
          this.check(await this.ask(2, join(u32(bytes.length), u32(crc32(bytes)), text.encode(`plugins/${names[f]}.op1p\0`))), 'Begin');
          for (let offset = 0; offset < bytes.length;) {
            checkCancel();
            const part = bytes.subarray(offset, offset + this.chunk);
            const r = await this.askRetry(3, join(u32(offset), part));
            const have = r.data.length >= 4 ? new DataView(r.data.buffer, r.data.byteOffset, r.data.byteLength).getUint32(0, true) : -1;
            if (r.status === 5 && have >= 0 && have <= bytes.length && ++resyncs <= 20) { offset = have; continue; }   /* a reply was lost: go on from where the OP-1 is */
            this.check(r, 'Send data');
            if (have !== offset + part.length) throw Error('OP1r reported an unexpected transfer offset');
            offset = have;
            const sent = done + offset, secs = (Date.now() - started) / 1000, rate = sent / Math.max(secs, 0.001);
            const size = n => n >= 1048576 ? `${(n / 1048576).toFixed(2)} MB` : `${(n / 1024).toFixed(1)} KB`;
            const left = secs > 3 ? Math.round((total - sent) / rate) : -1;
            const eta = left < 0 ? '' : left >= 90 ? `, about ${Math.round(left / 60)} min left` : `, about ${left} s left`;
            this.status(`Uploading ${label}${files.length > 1 ? ` (${names[f]}, ${f + 1} of ${files.length})` : ''}: ${Math.round(sent * 100 / total)}% (${size(sent)} of ${size(total)}${secs > 1 ? `, ${(rate / 1024).toFixed(1)} KB/s` : ''}${eta})`);
          }
          checkCancel(); this.check(await this.ask(4), 'Finish file (size and checksum)');
          done += bytes.length;
        }
        this.status(`${label[0].toUpperCase() + label.slice(1)} sent. On the OP-1 press T1 to install ${files.length > 1 ? 'them' : 'it'} and restart, or T2 to cancel.`);
        const deadline = Date.now() + 120000;
        while (Date.now() < deadline) {
          checkCancel(); committing = true;
          const r = await this.ask(5); committing = false;
          if (r.status === 0) {
            staging = false;
            this.status(what === 'jbsongs' ? 'Songbook installed. The OP-1 is restarting; your songs are in the Jazz Band song list (turn white).'
              : label.startsWith('sound pack') ? `${label[0].toUpperCase() + label.slice(1)} installed. The OP-1 is restarting; every Jazz Band player uses them (1.5: samples only).`
              : what === 'jazzband' ? 'OP1r accepted the update. Wait for the OP-1 to restart; check Jazz Band on the device.'
              : `Installed ${names.join(', ')}. The OP-1 is restarting; the new ${names.length > 1 ? 'plugins appear' : 'plugin appears'} in its synth or FX list.`);
            return;
          }
          if (r.status === 2) throw Error('Update cancelled on the OP-1');
          if (r.status !== 9) this.check(r, 'Apply update');
          await new Promise(resolve => setTimeout(resolve, 300));
        }
        throw Error('Timed out waiting for confirmation on the OP-1');
      } catch (e) {
        if (staging && !committing) { try { await this.askRetry(6); } catch (_) {} }
        if (committing) throw Error('Connection lost while applying the update. Its outcome is unknown; check the OP-1 before retrying.');
        throw e;
      } finally { this.busy = false; }
    }
  }
  return { roomFor, ensureRoom, songsTemplate, SONGS_TEMPLATES, leadToSong, songbookText, buildUsbSongbook, USB_BOOK_MAX, encodeMelody, decodeMelody, leadUnroll, MEL_PAIR, DATA_CHUNK, SOUND_PACKS, MEM_CAP, OP1R_MEM, pluginMem, planMemory, buildSongsPlugin, validateAnyPlugin, PLUGIN_KINDS, fnv1a, u32, join, crc32, pack7, unpack7, message, reply, validatePlugin, validateSongs, readLibrary, mergeSongs, Updater };
})();
if (typeof module !== 'undefined') module.exports = JazzCompanion;
