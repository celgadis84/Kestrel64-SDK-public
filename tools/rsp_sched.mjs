// Reschedule a region of an RSP microcode source (kgfx.S, kvid.S, kpost.S, ...) with RSPL's
// dependency scan and cycle model. Usage: node rsp_sched.mjs <file.S> <region> <ms> [--write out.S] [--seed N]
// Needs an RSPL checkout (https://github.com/HailToDodongo/rspl): RSPL_DIR, default ../rspl
// next to this repository. Regions are configured below. Exit branches inside a region
// become pseudo ops that read the live-in of their target; their delay slot is chosen after
// the search. The cost is the main path plus a weighted cost up to each exit.
import fs from 'fs';
import path from 'path';
import {pathToFileURL, fileURLToPath} from 'url';
const R = pathToFileURL(path.resolve(process.env.RSPL_DIR ||
  path.join(path.dirname(fileURLToPath(import.meta.url)), '../../rspl'), 'src/lib') + '/').href;
const {asm, ASM_TYPE} = await import(R + 'intsructions/asmWriter.js');
const {asmInitDep, OP_FLAG_IS_LIKELY, OP_FLAG_LIKELY_BRANCH, OP_FLAG_IS_STORE, OP_FLAG_IS_LOAD} = await import(R + 'optimizer/asmScanDeps.js');
const {evalFunctionCost} = await import(R + 'optimizer/eval/evalCost.js');

// kpost.S steps in chain order (g_px, then each optional step), as context for the next ones.
const KPRE = [['g_px', /jr\s+J0/], ['g_blur', /jr\s+J1/], ['g_bright', /jr\s+J2/], ['g_glow', /jr\s+J3/],
  ['g_grade', /jr\s+J4/], ['g_edge', /jr\s+J5/], ['g_curve', /jr\s+\$t1/]].map(([start, endAfter]) => ({start, endAfter}));
const REGIONS = {
  s3:  {start: 'tri_s3', endLabel: 'tri_nz', exits: {tri_done: {live: ['tret', 'outptr', 'ntri'], stores: false}},
        tailLikely: false},
  nz:  {start: 'tri_nz', endAfter: /beqz\s+nzk,\s*tri_nok/, exits: {tri_emit: {live: ['vsli', 'vslf', 'outptr', 'tend', 'tret', 'ntri'], stores: true}},
        tailLikely: true},
  nok: {start: 'tri_nok', endAfter: /beqz\s+\$t7,\s*tri_zst/, exits: {tri_zst: {live: ['vdyf', 'vdef', 'vfinf', 'blkz', 'tret', 'ntri', 'outptr'], stores: true}},
        tailLikely: true},
  // tri's head (vertex decode, cull cross product, clip-flag OR) up to the off-screen branch
  thead: {start: 'tri', endAfter: /bnez\s+clipor,\s*tri_rejclip/, exits: {tri_rejclip: {live: ['fl1', 'fl2', 'fl3', 'clipor',
        'p1', 'p2', 'p3', 'vnzi', 'olim', 'cullm', 'w0', 'tret', 'tri2', 'outptr', 'ntri', 'vhml', 'vmm', 'vneg', 'vtf'], stores: false}},
        tailLikely: false},
  // loops: the body ends with the back branch; cost = two iterations minus one, so stalls
  // across the back edge count. mem.groups: base registers into the same buffer (offsets
  // compared as if the base were equal); different groups never alias. Bases outside every
  // group keep their order against every other base. mem.baseVal: constant base values.
  vtx: {start: 'vtx_iter', endAfter: /bgtz\s+vcount,\s*vtx_iter/, exits: {}, tailLikely: true, loop: true,
        dead: ['vtmp'], mem: {groups: [['vinp'], ['outa', 'outb'], ['flga', 'flgb']]}},
  // kvid.S colour conversion group loop: chroma/luma reads (U, V, Y planes) never alias the
  // RGB output buffer.
  cgrp: {start: 'c_grp', endAfter: /bnez\s+ngrp,\s*c_grp/, exits: {}, tailLikely: true, loop: true,
        mem: {groups: [['uptr', 'vptr', 'yptr', 'y2ptr'], ['optr', 'o2ptr']]}},
  // kvid.S IDCT + reconstruction of one block: COEF reads never alias the pixel rows; the
  // prediction loads (pptr) and the stores (dst) walk the same rows.
  rows: {start: 'blk_rows', endLabel: 'blk_next', exits: {}, tailLikely: false,
        mem: {groups: [['dst', 'pptr'], ['$zero']]}},
  // kvid.S coefficient scatter: the {index, value} list (cur) never aliases COEF.
  scat: {start: 'scatter', endAfter: /bnez\s+ncoef,\s*scatter/, exits: {}, tailLikely: true, loop: true,
        mem: {groups: [['cur'], ['cidx', 'cidx2']]}},
  // kvid.S motion copies: the DMA'd source windows (min) never alias the strip rows (mout).
  mcy: {start: 'mc_y', endAfter: /bnez\s+mcnt,\s*mc_y/, exits: {}, tailLikely: true, loop: true,
        mem: {groups: [['min', 'min2'], ['mout', 'mout2']]}},
  mcc: {start: 'mc_c', endAfter: /bnez\s+mcnt,\s*mc_c/, exits: {}, tailLikely: true, loop: true,
        mem: {groups: [['min'], ['mout']]}},
  // kpost.S per-group steps: each ends in a jump to the next enabled one, so any earlier
  // step (g_px always) can run right before it; pre lists them (see preSeqs).
  kpx:    {start: 'g_px', endAfter: /jr\s+J0/, exits: {}, tailLikely: false,
           mem: {groups: [['gY', 'gU', 'gD', 'gZ', 'gZd', 'gP', 'gG'], ['gO']]}},
  kblur:  {start: 'g_blur', endAfter: /jr\s+J1/, exits: {}, tailLikely: false, pre: KPRE.slice(0, 1),
           mem: {groups: [['gY', 'gU', 'gD', 'gZ', '$t1']]}},
  kbright: {start: 'g_bright', endAfter: /jr\s+J2/, exits: {}, tailLikely: false, pre: KPRE.slice(0, 2)},
  kglow:  {start: 'g_glow', endAfter: /jr\s+J3/, exits: {}, tailLikely: false, pre: KPRE.slice(0, 3)},
  kgrade: {start: 'g_grade', endAfter: /jr\s+J4/, exits: {}, tailLikely: false, pre: KPRE.slice(0, 4)},
  kedge:  {start: 'g_edge', endAfter: /jr\s+J5/, exits: {}, tailLikely: false, pre: KPRE.slice(0, 5),
           mem: {groups: [['gZ', 'gZd', '$t1']]}},
  kcurve: {start: 'g_curve', endAfter: /jr\s+\$t1/, exits: {}, tailLikely: false, pre: KPRE.slice(0, 6)},
  kmix:   {start: 'g_mix', endLabel: 'g_pack', exits: {}, tailLikely: false, pre: KPRE.slice(0, 7)},
  // ksdf.S phase A: the primitive distance tails (each ends in `b a_comb`) and the combine,
  // costed after the three distance tails that feed it (pre).
  asph:  {start: 'a_sphere', endAfter: /b\s+a_comb/, exits: {}, tailLikely: false},
  abox:  {start: 'a_box', endAfter: /b\s+a_comb/, exits: {}, tailLikely: false},
  acaps: {start: 'a_caps', endLabel: 'a_comb', exits: {}, tailLikely: false},
  ac1:   {start: 'a_c1', endAfter: /bnez\s+\$t3,\s*a_cmax/, exits: {}, tailLikely: false,
          pre: [{start: 'a_sphere', endAfter: /b\s+a_comb/}, {start: 'a_box', endAfter: /b\s+a_comb/},
                {start: 'a_caps', endAfter: /vsub\s+vb,\s*vb,\s*vp0\[3\]\s*$/}]},
  // ksdf.S phase B: one group of 8 cells (corner loads, gradient, normal, vertex stores).
  bg:    {start: 'b_g', endAfter: /bne\s+\$t5,\s*\$t4,\s*b_g/, exits: {}, tailLikely: true, loop: true},
  // ksdfr.S scene loop: the primitive distance tails, the combine chain (with the next
  // record's prefetch) and the ray point before each scene call.
  rsph:  {start: 'sc_sphere', endAfter: /b\s+sc_comb/, exits: {}, tailLikely: false},
  rbox:  {start: 'sc_box', endAfter: /b\s+sc_comb/, exits: {}, tailLikely: false},
  rcaps: {start: 'sc_caps', endLabel: 'sc_comb', exits: {}, tailLikely: false},
  rc1:   {start: 'sc_c1', endAfter: /bnez\s+\$t2,\s*sc_cmax/, exits: {}, tailLikely: false},
  rstep: {start: 'r_step', endAfter: /jal\s+scene/, exits: {}, tailLikely: false},
  // kgfx.S overlays: matrix stack multiply, point lights, audio mix group, ADPCM frame,
  // particle pair head, sprite emit.
  msmp:  {start: 'ms_mp', endAfter: /bnez\s+\$t3,\s*ms_mp/, exits: {}, tailLikely: true, loop: true},
  pl:    {start: 'pl_loop', endAfter: /bnez\s+pcnt,\s*pl_loop/, exits: {}, tailLikely: true, loop: true},
  agrp:  {start: 'aud_gather', endAfter: /bgtz\s+agrp,\s*aud_gather/, exits: {}, tailLikely: true, loop: true},
  adfrm: {start: 'ad_frame', endAfter: /bnez\s+adfrm,\s*ad_frame/, exits: {}, tailLikely: true, loop: true},
  ppair: {start: 'part_room', endAfter: /beqz\s+\$at,\s*part_pair/, exits: {}, tailLikely: true, loop: true},
  // k2d.S: a pass's vector part (transpose in, TEXRECT math, transpose out) up to the copy-out's
  // gleft test, whose branch goes to out_tail or falls into out_go.
  k2dv:  {start: 'pass_ld', endAfter: /^bnez\s+\$t1,\s*out_tail/, exits: {out_tail: {live: ['gleft', 'gptr', '$t0', 'outptr', 'slast', '$v16', '$v17', '$v18', '$v19', '$v20', '$v21', '$v22', '$v23'], stores: true}}, tailLikely: false},
  rawrdp: {start: 'raw_rdp', endAfter: /^j\s+cmd_rdp/, exits: {cmd_rdp: {live: ['w0', 'w1', 'cmdcur', 'cmdptr', 'cmdend'], stores: false}}, tailLikely: false},
  semit: {start: 'spr_emit', endAfter: /beq\s+\$t9,\s*slast,\s*spr_rect/, exits: {}, tailLikely: false},
  // k2d.S BSTART TILE fast path: the per-tile header (LOAD_TILE + bases) and the rect loop
  // (rect reads from the record never alias the OUTBUF stores).
  bsgo:  {start: 'bs_go', endLabel: 'bs_q', exits: {}, tailLikely: false},
  bsq:   {start: 'bs_q', endAfter: /bne\s+\$gp,\s*\$t6,\s*bs_q/, exits: {}, tailLikely: true, loop: true,
          mem: {groups: [['$gp'], ['outptr']]}},
  // k2d.S BSTART TEX band: the TEXRECT of one band (constants from DMEM, output to OUTBUF).
  // TILE clipping path: the kept rects (BRS scratch) to TEXRECTs.
  bsr:   {start: 'bs_rect', endAfter: /bne\s+\$gp,\s*\$sp,\s*bs_rect/, exits: {}, tailLikely: true, loop: true,
          mem: {groups: [['$gp'], ['outptr']]}},
  btr:   {start: 'bt_rect', endAfter: /bnez\s+\$t0,\s*bt_band/, exits: {}, tailLikely: true},
  light: {start: 'light_loop', endAfter: /bnez\s+lcnt,\s*light_loop/, exits: {}, tailLikely: true, loop: true,
        dead: ['vtmp'], mem: {groups: [['lst', 'lcur', 'lcurb'], ['lbase', '$zero']], baseVal: {lbase: 'LIGHTS'}}},
  // a walker microcode's triangle setup, in its steps
  xs3:   {start: 'tri_s3', endAfter: /bnez\s+\$t5,\s*tri_nz_k/, tailLikely: false,
          exits: {setc_done: {live: ['$ra'], stores: false}, tri_zero: {live: ['$k0', 'outptr', '$ra'], stores: false}}},
  xnz:   {start: 'tri_nz', endAfter: /beqz\s+\$t6,\s*tri_nok/, exits: {}, tailLikely: true},
  xnok:  {start: 'tri_nok', endAfter: /beqz\s+\$k1,\s*tri_shift/, exits: {}, tailLikely: true},
  xsh:   {start: 'tri_shift', endAfter: /jr\s+\$ra/, exits: {}, tailLikely: false},
};
const DEAD_OUT = ['vjunk', ...(REGIONS[process.argv[3]] && REGIONS[process.argv[3]].dead || [])];

const args = process.argv.slice(2);
const [srcPath, regName, msStr] = args;
const writeIdx = args.indexOf('--write');
const outPath = writeIdx >= 0 ? args[writeIdx + 1] : null;
// --iters N: a fixed number of search steps instead of the time budget (deterministic output,
// for build-time use by tools/kgfx_sched.py); --keep-equal: emit the original order unless the
// best one is strictly cheaper.
const itersIdx = args.indexOf('--iters');
const itersMax = itersIdx >= 0 ? parseInt(args[itersIdx + 1]) : 0;
const keepEqual = args.includes('--keep-equal');
const seedIdx = args.indexOf('--seed');
let seed = seedIdx >= 0 ? parseInt(args[seedIdx + 1]) : 12345;
const rand = () => { seed = (seed * 1103515245 + 12345) & 0x7fffffff; return seed / 0x80000000; };
const cfg = REGIONS[regName];
const lines = fs.readFileSync(srcPath, 'utf8').split(/\r?\n/);

// ---- pass over the file: defs, equs, region bounds ----
const defs = {}; const equs = {};
let startLine = -1, endLine = -1, defsAtStart = null;
const evalExpr = (e) => {
  const s = e.replace(/[A-Za-z_][A-Za-z0-9_]*/g, n => (n in equs ? '(' + equs[n] + ')' : (/^0x/i.test(n) ? n : 'NaN')));
  if (!/^[\s0-9a-fA-FxX+\-*/()<>|&~NaN]*$/.test(s)) return NaN;
  try { return Function('return (' + s + ')')(); } catch { return NaN; }
};
for (let i = 0; i < lines.length; i++) {
  const t = lines[i].replace(/\/\/.*$/, '').trim();
  let m;
  if ((m = t.match(/^\.def\s+(\S+)\s+(.+)$/))) { if (startLine < 0) defs[m[1]] = m[2].trim(); }
  else if ((m = t.match(/^\.undef\s+(\S+)/))) { if (startLine < 0) delete defs[m[1]]; }
  else if ((m = t.match(/^\.equ\s+(\w+)\s*,\s*(.+)$/))) { const v = evalExpr(m[2]); if (!isNaN(v)) equs[m[1]] = v; }
  if (startLine < 0 && t === cfg.start + ':') { startLine = i; defsAtStart = {...defs}; continue; }
  if (startLine >= 0 && endLine < 0) {
    if (cfg.endLabel && t === cfg.endLabel + ':') { endLine = i; break; }
    if (cfg.endAfter && cfg.endAfter.test(t)) {
      // include the delay slot
      let j = i + 1;
      while (!lines[j].replace(/\/\/.*$/, '').trim()) j++;
      endLine = j + 1; break;
    }
  }
}
if (startLine < 0 || endLine < 0) throw new Error('region not found');

// ---- parse the region ----
const LOADS = {lb: 1, lbu: 1, lh: 2, lhu: 2, lw: 4, lsv: 2, llv: 4, ldv: 8, luv: 8, lqv: 16, lpv: 8, lrv: 16, lbv: 1, ltv: 16};
const STORES = {sb: 1, sh: 2, sw: 4, ssv: 2, slv: 4, sdv: 8, suv: 8, sqv: 16, spv: 8, srv: 16, sbv: 1, stv: 16};
const VMEM = new Set(['lsv', 'llv', 'ldv', 'luv', 'lqv', 'lpv', 'lrv', 'lbv', 'ssv', 'slv', 'sdv', 'suv', 'sqv', 'spv', 'srv', 'sbv', 'ltv', 'stv']);
const ONE_SRC = new Set(['vrcp', 'vrcph', 'vrcpl', 'vrsq', 'vrsqh', 'vrsql', 'vmov']);
const BR = {beqz: 'beq', bnez: 'bne', beq: 'beq', bne: 'bne', bltz: 'bltz', bgez: 'bgez', blez: 'blez', bgtz: 'bgtz', j: 'j', jal: 'jal', jr: 'jr', b: 'beq'};

const regDefs = {...defsAtStart};
const resolve = (name) => { let n = name, k = 0; while (n in regDefs && k++ < 8) n = regDefs[n]; return n; };
const vreg = (r) => { const m = r.match(/^\$v(\d+)$/); if (!m) throw new Error('not a vreg: ' + r); return '$v' + m[1].padStart(2, '0'); };
const sreg = (r) => { if (/^\$v\d+$/.test(r) && !['$v0', '$v1'].includes(r)) throw new Error('vector reg in scalar slot: ' + r); return r; };
const ctrl = (r) => ({vcc: '$vcc', vco: '$vco', vce: '$vce'}[r] || r);

function splitOps(s) { return s.split(',').map(x => x.trim()).filter(Boolean); }
function vecOperand(tok, isDest, op) {
  const m = tok.match(/^([^\[]+)(?:\[(\d+)([qh]?)\])?$/);
  const r = vreg(resolve(m[1].trim()));
  if (m[2] === undefined) return r;
  const e = parseInt(m[2]);
  if (m[3] === 'q') return r + '.q' + e;
  if (m[3] === 'h') return r + '.h' + e;
  return r + '.e' + e;
}
function memOperand(tok) {
  const m = tok.match(/^(.*)\(([^)]+)\)$/);
  const base = resolve(m[2].trim());
  const offs = m[1].trim() || '0';
  return {base, offs, text: offs + '(' + base + ')'};
}

const items = []; // {kind, text, op?}
const regionDefs = [], regionUndefs = [];
let pendingPre = [];
let opId = 0;
for (let i = startLine + 1; i < endLine; i++) {
  const raw = lines[i];
  const t = raw.replace(/\/\/.*$/, '').trim();
  let m;
  if (!t) { pendingPre.push(raw); continue; }
  if ((m = t.match(/^\.def\s+(\S+)\s+(.+)$/))) {
    if (m[1] in regDefs && regDefs[m[1]] !== m[2].trim()) throw new Error('name redefined in region: ' + m[1]);
    regDefs[m[1]] = m[2].trim(); regionDefs.push(raw); continue;
  }
  if ((m = t.match(/^\.undef\s+(\S+)/))) { regionUndefs.push(raw); continue; } // keep the name: later ops cannot use it anyway
  if (/^\w+:$/.test(t)) { pendingPre.push(raw); continue; }
  if (t.startsWith('.')) throw new Error('directive in region: ' + t);
  const {a, mem, isBranch, exit, mn} = mkAsm(t);
  const it = {kind: 'op', id: opId++, text: raw, pre: pendingPre, a, mem, isBranch, exit, mn};
  pendingPre = [];
  items.push(it);
}
const trailing = pendingPre;

// Parse one instruction (comment stripped) into an RSPL asm object with its dependencies.
function mkAsm(t) {
  const mm = t.match(/^(\w+)\s*(.*)$/);
  const mn = mm[1]; const ops = splitOps(mm[2]);
  let rop = mn, rargs = [], mem = null, exit = null, isBranch = false;
  if (mn in BR) {
    isBranch = true;
    rop = BR[mn];
    if (mn === 'beqz' || mn === 'bnez') rargs = [sreg(resolve(ops[0])), '$zero', ops[1]];
    else if (mn === 'b') rargs = ['$zero', '$zero', ops[0]];
    else if (mn === 'j' || mn === 'jal') rargs = [ops[0]];
    else if (mn === 'jr') rargs = [sreg(resolve(ops[0]))];
    else rargs = [...ops.slice(0, -1).map(o => sreg(resolve(o))), ops[ops.length - 1]];
    const target = ops[ops.length - 1];
    if (cfg.exits[target]) exit = target;
  } else if (VMEM.has(mn)) {
    const v = vecOperand(ops[0]);
    const [rv, el] = v.split('.e');
    const mo = memOperand(ops[1]);
    rargs = [rv, el === undefined ? 0 : parseInt(el), mo.text];
    mem = {base: mo.base, offs: mo.offs, size: (LOADS[mn] || STORES[mn]), store: mn in STORES};
  } else if (mn in LOADS || mn in STORES) {
    const mo = memOperand(ops[1]);
    rargs = [sreg(resolve(ops[0])), mo.text];
    mem = {base: mo.base, offs: mo.offs, size: LOADS[mn] || STORES[mn], store: mn in STORES};
  } else if (mn === 'mtc2' || mn === 'mfc2') {
    const m2 = ops[1].match(/^([^\[]+)\[(\d+)\]$/);
    const r = vreg(resolve(m2[1].trim())); const e = parseInt(m2[2]);
    const lane = (e & 1) ? r : r + '.e' + (e >> 1);
    rargs = [sreg(resolve(ops[0])), lane];
  } else if (mn === 'ctc2' || mn === 'cfc2') {
    rargs = [sreg(resolve(ops[0])), ctrl(ops[1])];
  } else if (mn === 'vsar') {
    rargs = [vecOperand(ops[0])];
  } else if (mn.startsWith('v')) {
    if (ONE_SRC.has(mn)) rargs = [vecOperand(ops[0], true, mn), vecOperand(ops[1])];
    else rargs = [vreg(resolve(ops[0])), ...ops.slice(1).map(o => vecOperand(o))];
  } else {
    rargs = ops.map(o => { const r = resolve(o); return r.startsWith('$') ? sreg(r) : o; });
  }
  let a; try { a = asm(rop, rargs); asmInitDep(a); } catch (e) { throw new Error(e.message + " in: " + t); }
  a.annotations = [];
  a.type = ASM_TYPE.OP;
  if (isBranch && !(exit ? false : cfg.tailLikely) && rop !== 'jr' && rop !== 'j') a.opFlags &= ~(OP_FLAG_IS_LIKELY | OP_FLAG_LIKELY_BRANCH);
  // lrv completes an unaligned lqv into the same register: both are partial writes, so make
  // lrv read its target too (it must stay after the lqv, readers after both).
  if (mn === 'lrv') {
    a.depsSourceIdx = [...a.depsSourceIdx, ...a.depsTargetIdx];
    a.depsSourceMask |= a.depsTargetMask;
  }
  a.debug = {stall: 0, paired: false, cycle: 0, reorderCount: 0};
  return {a, mem, isBranch, exit, mn};
}

// Fixed context (cfg.pre): code that can run right before the region, e.g. the possible
// predecessors of a jump-chained step. Each is {start, endAfter}: its instructions (jumps
// dropped, delay slots kept) are put in front of the region when costing, so latency carried
// in from it counts; the region's cost is averaged over the predecessors.
const preSeqs = (cfg.pre || []).map(p => {
  let i = lines.findIndex(l => l.replace(/\/\/.*$/, '').trim() === p.start + ':');
  if (i < 0) throw new Error('pre region not found: ' + p.start);
  const seq = [];
  for (i++; i < lines.length; i++) {
    const t = lines[i].replace(/\/\/.*$/, '').trim();
    if (!t || /^\w+:$/.test(t) || t.startsWith('.')) continue;
    const r = mkAsm(t);
    const end = p.endAfter.test(t);
    if (!r.isBranch) seq.push(r.a);
    if (end && !r.isBranch) break;
    if (end) {
      while (!lines[++i].replace(/\/\/.*$/, '').trim()) ;
      seq.push(mkAsm(lines[i].replace(/\/\/.*$/, '').trim()).a);
      break;
    }
  }
  return seq;
});

// ---- build the schedulable list: exits -> pseudo ops (delay slot first), tail fixed ----
const lanesOf = (name) => {
  const r = resolve(name);
  if (/^\$v\d+$/.test(r) && !['$v0', '$v1'].includes(r) && !['ntri'].includes(name)) {
    const v = vreg(r); return Array.from({length: 8}, (_, k) => v + '_' + k);
  }
  return [r];
};
const {REG_INDEX_MAP} = await import(R + 'optimizer/asmScanDeps.js');
const deadOut = new Set(DEAD_OUT.flatMap(n => lanesOf(n).map(x => REG_INDEX_MAP[x])));

let ops = [];
const tail = [];
for (let k = 0; k < items.length; k++) {
  const it = items[k];
  if (it.isBranch) {
    const delay = items[k + 1];
    if (!it.exit) {
      if (k + 2 !== items.length) throw new Error('non-exit branch inside region: ' + it.text);
      tail.push(it, delay); break;
    }
    // delay slot executes on both paths, before the target: it goes before the pseudo op
    ops.push(delay);
    const ex = cfg.exits[it.exit];
    const srcRegs = [...it.a.depsSourceIdx];
    for (const n of ex.live) for (const l of lanesOf(n)) srcRegs.push(REG_INDEX_MAP[l]);
    it.exitW = ex.weight === undefined ? 0.25 : ex.weight;
    ops.push({kind: 'op', id: opId++, pseudo: true, branch: it, delayOrig: delay, exitCfg: ex,
              liveSet: new Set(ex.live.flatMap(n => lanesOf(n).map(x => REG_INDEX_MAP[x]))),
              src: srcRegs, tgt: [], text: it.text, pre: it.pre, mem: null});
    k++;
    continue;
  }
  ops.push(it);
}
for (const o of [...ops, ...tail]) if (!o.pseudo) { o.src = o.a.depsSourceIdx; o.tgt = o.a.depsTargetIdx; }

// ---- original dependencies: reaching writers, final writers, memory order ----
const N = ops.length;
const reach = new Map(); // id -> [[reg, writerId]]
{
  const last = new Map();
  for (const o of ops) {
    reach.set(o.id, o.src.map(r => [r, last.has(r) ? last.get(r) : -1]));
    for (const r of o.tgt) last.set(r, o.id);
  }
  // the tail reads too
  for (const o of tail) for (const r of o.src) if (last.has(r)) o._tailReach = (o._tailReach || []).concat([[r, last.get(r)]]);
  var finalW = [...last.entries()].filter(([r]) => !deadOut.has(r));
}
const order = []; // pairs [a, b]: a before b
const offNum = (s) => { const v = evalExpr(s); return isNaN(v) ? null : v; };
const memCfg = cfg.mem || {groups: []};
const groupOf = (base) => memCfg.groups.findIndex(g => g.some(n => resolve(n) === base));
const baseOff = (base) => {
  for (const [n, e] of Object.entries(memCfg.baseVal || {})) if (resolve(n) === base) return offNum(e);
  return 0;
};
for (let i = 0; i < N; i++) for (let j = i + 1; j < N; j++) {
  const a = ops[i], b = ops[j];
  if (a.mem && b.mem && (a.mem.store || b.mem.store)) {
    const ga = groupOf(a.mem.base), gb = groupOf(b.mem.base);
    const same = a.mem.base === b.mem.base || (ga >= 0 && ga === gb);
    if (same) {
      let oa = offNum(a.mem.offs), ob = offNum(b.mem.offs);
      const ba = baseOff(a.mem.base), bb = baseOff(b.mem.base);
      const ov = (oa === null || ob === null || ba === null || bb === null) ? true
        : (oa + ba < ob + bb + b.mem.size && ob + bb < oa + ba + a.mem.size);
      if (ov) order.push([a.id, b.id]);
    } else if (ga < 0 || gb < 0) order.push([a.id, b.id]);
  }
  if (b.pseudo && b.exitCfg.stores && a.mem && a.mem.store) order.push([a.id, b.id]);
  if (a.pseudo && a.exitCfg.noHoist) order.push([a.id, b.id]);
}

function valid(seq) {
  const last = new Map(); const pos = new Map();
  seq.forEach((o, i) => pos.set(o.id, i));
  for (const [a, b] of order) if (pos.get(a) > pos.get(b)) return false;
  for (const o of seq) {
    for (const [r, w] of reach.get(o.id)) if ((last.has(r) ? last.get(r) : -1) !== w) return false;
    for (const r of o.tgt) last.set(r, o.id);
  }
  for (const [r, w] of finalW) if (last.get(r) !== w) return false;
  return true;
}

const nopA = (() => { const a = asm('nop', []); a.annotations = []; a.type = ASM_TYPE.OP; asmInitDep(a); a.debug = {stall: 0}; return a; })();
function materialize(seq) {
  const out = []; // {a, text, pre, isDelay?}
  for (let i = 0; i < seq.length; i++) {
    const o = seq[i];
    if (!o.pseudo) { out.push({a: o.a, o}); continue; }
    out.push({a: o.branch.a, o: o.branch, br: true});
    const y = seq[i + 1];
    const ok = y && !y.pseudo && !y.tgt.some(r => o.liveSet.has(r));
    if (ok) { out.push({a: y.a, o: y}); i++; }
    else out.push({a: nopA, o: null, nop: true});
  }
  for (const t of tail) out.push({a: t.a, o: t});
  return out;
}
// main path + weight * cycles up to each exit (its delay slot included): a rare exit path
// should not pay for work hoisted above its branch without bound
function costParts(seq) {
  const m = materialize(seq);
  for (const x of m) x.a.debug.stall = 0;
  const one = m.map(x => x.a);
  let main;
  if (preSeqs.length) {
    main = 0;
    for (const p of preSeqs) {
      for (const a of p) a.debug.stall = 0;
      main += evalFunctionCost({asm: p.concat(one)}) - preCost.get(p);
    }
    main /= preSeqs.length;
  } else main = cfg.loop ? evalFunctionCost({asm: one.concat(one)}) - evalFunctionCost({asm: one})
                         : evalFunctionCost({asm: one});
  let side = 0;
  for (let k = 0; k < m.length; k++) if (m[k].br) {
    const w = m[k].o.exitW;
    side += w * evalFunctionCost({asm: m.slice(0, k + 2).map(x => x.a)});
  }
  return [main, side];
}
function cost(seq) { const [a, b] = costParts(seq); return a + b; }
const preCost = new Map(preSeqs.map(p => [p, evalFunctionCost({asm: p})]));

if (!valid(ops)) throw new Error('original order fails validation (model bug)');
const c0 = cost(ops);
let cur = ops.slice(), cc = c0, best = cur.slice(), bc = c0;
const ms = parseInt(msStr || '5000');
const tEnd = Date.now() + ms;
let it = 0, acc = 0;
const more = () => itersMax ? it < itersMax : Date.now() < tEnd;
const progress = () => itersMax ? 1 - it / itersMax : (tEnd - Date.now()) / ms;
while (more()) {
  for (let rep = 0; rep < 200; rep++) {
    if (itersMax && it >= itersMax) break;
    it++;
    const i = Math.floor(rand() * N);
    const span = rand() < 0.7 ? 6 : 24;
    let t = i + Math.floor((rand() * 2 - 1) * span);
    if (t < 0 || t >= N || t === i) continue;
    const cand = cur.slice(); const [x] = cand.splice(i, 1); cand.splice(t, 0, x);
    if (!valid(cand)) continue;
    const c = cost(cand);
    const frac = progress();
    const T = 0.05 + 1.5 * Math.max(0, frac);
    if (c <= cc || rand() < Math.exp(-(c - cc) / T)) {
      cur = cand; cc = c; acc++;
      if (c < bc) { bc = c; best = cand.slice(); }
    }
  }
}
if (keepEqual && !(bc < c0)) best = ops.slice();
const p0 = costParts(ops), p1 = costParts(best);
console.log(`region ${regName}: ${N} ops + ${tail.length} tail, cycles ${p0[0]} -> ${p1[0]}, exit-weighted ${p0[1].toFixed(1)} -> ${p1[1].toFixed(1)}  (iters ${it}, accepted ${acc})`);

// ---- emit ----
const m = materialize(best);
const outLines = [];
for (const d of regionDefs) outLines.push(d);
let stallTxt = [];
{ const mm = materialize(best); for (const x of mm) x.a.debug.stall = 0; evalFunctionCost({asm: mm.map(x => x.a)});
  for (const x of mm) if (x.a.debug.stall) stallTxt.push(`  stall ${x.a.debug.stall}: ${(x.o ? x.o.text : 'nop').trim()}`); }
for (const x of m) {
  if (x.nop) { outLines.push('    nop'); continue; }
  const o = x.o;
  for (const p of o.pre || []) outLines.push(p);
  outLines.push(o.text);
}
for (const p of trailing) outLines.push(p);
for (const u of regionUndefs) outLines.push(u);
console.log(stallTxt.length ? 'stalls left (model):\n' + stallTxt.join('\n') : 'no stalls left (model)');
if (outPath) {
  const res = [...lines.slice(0, startLine + 1), ...outLines, ...lines.slice(endLine)];
  fs.writeFileSync(outPath, res.join('\n'));
  console.log('wrote ' + outPath);
}
