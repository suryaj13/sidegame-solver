// Runs sgs (the C++ solver compiled to WebAssembly by `make wasm`) off the page's main thread.
// The page posts {id, args}; this posts back {type:'out'} lines as the command prints them, then {type:'done'}.
// Library and policy files are fetched the first time the solver opens them, so a hit/stand question
// downloads a few KB and only a betting question on a stored flop pulls that flop's solve.
'use strict';

const here = (p) => new URL(p, self.location.href).href;
const post = (type, extra) => postMessage(Object.assign({ type }, extra));
const lazy = new Map();   // absolute path inside the solver's file system -> path under sgs/fs/
let ready = null;

function normalize(path, cwd) {
  const parts = [];
  for (const s of ((path[0] === '/' ? '' : cwd + '/') + path).split('/')) {
    if (!s || s === '.') continue;
    if (s === '..') parts.pop(); else parts.push(s);
  }
  return '/' + parts.join('/');
}

function boot() {
  if (ready) return ready;
  ready = (async () => {
    importScripts(here('sgs/sgs.js'));
    const listing = await fetch(here('sgs/fs/index.json'));
    if (!listing.ok) throw new Error('sgs/fs/index.json did not load');
    const files = await listing.json();
    const M = await createSgs({
      print: (text) => post('out', { text }),
      printErr: (text) => post('out', { text, err: true }),
      locateFile: (f) => here('sgs/' + f),
      mainScriptUrlOrBlob: here('sgs/sgs.js'),
    });
    const FS = M.FS;
    const mkdirp = (dir) => {
      let cur = '';
      for (const s of dir.split('/').filter(Boolean)) {
        cur += '/' + s;
        try { FS.mkdir(cur); } catch (e) { /* already there */ }
      }
    };
    for (const rel of files) lazy.set('/' + rel, rel);
    ['/data', '/library', '/out', '/cache'].forEach(mkdirp);
    FS.chdir('/');
    const open = FS.open;
    FS.open = function (path, ...rest) {
      if (typeof path === 'string') {
        const abs = normalize(path, FS.cwd());
        const rel = lazy.get(abs);
        if (rel) {
          lazy.delete(abs);   // before writeFile, which comes back through here
          const x = new XMLHttpRequest();
          x.open('GET', here('sgs/fs/' + rel), false);
          x.responseType = 'arraybuffer';
          x.send();
          if (x.status === 200) {
            mkdirp(abs.slice(0, abs.lastIndexOf('/')));
            FS.writeFile(abs, new Uint8Array(x.response));
            post('fetched', { file: rel, bytes: x.response.byteLength });
          }
        }
      }
      return open.call(FS, path, ...rest);
    };
    return M;
  })();
  return ready;
}

function run(M, args) {
  const argv = ['sgs', ...args];
  const ptrs = argv.map((a) => M.allocateUTF8(a));
  const table = M._malloc(4 * (ptrs.length + 1));
  ptrs.forEach((p, i) => { M.HEAP32[(table >> 2) + i] = p; });
  M.HEAP32[(table >> 2) + ptrs.length] = 0;
  try {
    return M._sgs_run(argv.length, table);
  } finally {
    ptrs.forEach((p) => M._free(p));
    M._free(table);
  }
}

// Files a command was asked to write (--out, --json, --tsv) go back to the page as downloads.
function written(M, args) {
  const out = [];
  args.forEach((a, i) => {
    if (!['--out', '--json', '--tsv'].includes(a) || !args[i + 1]) return;
    try {
      const data = M.FS.readFile(normalize(args[i + 1], '/'));
      out.push({ name: args[i + 1].split('/').pop(), data });
    } catch (e) { /* the command did not get that far */ }
  });
  return out;
}

onmessage = async (e) => {
  const { id, args } = e.data;
  try {
    const M = await boot();
    if (!args) { post('ready', { id, cores: navigator.hardwareConcurrency || 2 }); return; }
    const t0 = performance.now();
    const rc = run(M, args);
    const files = written(M, args);
    postMessage({ type: 'done', id, rc, ms: performance.now() - t0, files }, files.map((f) => f.data.buffer));
  } catch (err) {
    post('done', { id, rc: -1, error: String(err && err.message || err) });
  }
};
