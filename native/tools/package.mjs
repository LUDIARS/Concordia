#!/usr/bin/env node
// C++ 版の実行ファイルを、ビルドしていない PC へ届けるための 1 組にまとめ、受け取った側で確かめる (CI の native.yml と、届いた PC が使う)。
//
//   node native/tools/package.mjs make  --build <ビルドのフォルダ> --revision <コミット> --out <出力> [--web <web/dist>] [--config Release] [--service concordia-worker]
//   node native/tools/package.mjs check --from <make の出力> --revision <使うコミット> --to <無いか空のフォルダ>
//   node native/tools/package.mjs smoke --dir <check で広げたフォルダ>
//
// 管制 (concordia) と、各環境に置くワーカー (concordia-worker) は別の 1 組。make の --service で選び、相手の実行ファイルが混ざっていれば作らない。画面は管制の 1 組にだけ入る
//
// make  : cmake の install が置く物を <service>.tar.gz にし、コミット・OS・CPU・SHA-256 を MANIFEST.json に書く
// check : コミット・OS・CPU・SHA-256 のどれかが違えば、広げずに 1 で終わる
// smoke : (ワーカー) 版を答えることと、設定が無ければ何も開かずに終わることを見る
// smoke : (管制) 空の DB と仮の設定で起動し、/v1/health と (画面があれば) / の答えを見て止める。外のサービスにも本番の DB にもつながない
// 要る物は Node 20 以上と tar (Windows は OS に付いてくる物)。ほかの部品は要らない。
import { spawn, spawnSync, execFileSync } from 'node:child_process';
import { createHash, randomBytes } from 'node:crypto';
import { cpSync, existsSync, mkdirSync, mkdtempSync, readFileSync, readdirSync, rmSync, writeFileSync } from 'node:fs';
import { createServer } from 'node:net';
import { tmpdir } from 'node:os';
import { join, resolve } from 'node:path';
import { parseArgs } from 'node:util';

const MANIFEST = 'MANIFEST.json';
const REVISION = /^[0-9a-f]{40}$/;
const SERVICES = {
  concordia: { component: 'package', programs: ['concordia', 'concordia-cli', 'concordia-mcp', 'concordia-management-mcp'] },
  'concordia-worker': { component: 'worker-package', programs: ['concordia-worker'] },
};
const START_LIMIT_MS = 30_000;

const suffix = process.platform === 'win32' ? '.exe' : '';

export class PackageError extends Error {}

function need(value, name) {
  if (!value) throw new PackageError(`--${name} が要る`);
  return value;
}

function serviceOf(name) {
  if (!Object.hasOwn(SERVICES, name)) throw new PackageError(`知らない service: ${name}`);
  return SERVICES[name];
}
const archiveOf = (service) => `${service}.tar.gz`;

function revisionOf(value) {
  if (!REVISION.test(need(value, 'revision'))) throw new PackageError('--revision はコミットの 40 桁を書く');
  return value;
}

//tar はどちらの OS でも相対の名前で動かす (Windows の tar は C: を遠くの PC の名前と読む物がある)
const tar = (args, cwd) => execFileSync(process.platform === 'win32' ? join(process.env.SystemRoot ?? 'C:\\Windows', 'System32', 'tar.exe') : 'tar', args, { cwd, stdio: 'inherit' });
const sha256 = (path) => createHash('sha256').update(readFileSync(path)).digest('hex');

export function make({ build, revision, out, web, config = 'Release', service = 'concordia' }) {
  revisionOf(revision);
  const { component, programs } = serviceOf(service);
  if (web && service !== 'concordia') throw new PackageError(`${service} に画面は入れない`);
  const archive = archiveOf(service);
  const target = resolve(need(out, 'out'));
  if (existsSync(target) && readdirSync(target).length > 0) throw new PackageError(`${target} が空でない`);
  mkdirSync(target, { recursive: true });
  const stage = mkdtempSync(join(tmpdir(), 'concordia-package-'));
  try {
    const strip = process.platform === 'win32' ? [] : ['--strip'];
    execFileSync('cmake', ['--install', resolve(need(build, 'build')), '--config', config, '--component', component, '--prefix', stage, ...strip], { stdio: 'inherit' });
    for (const name of programs) {
      if (!existsSync(join(stage, name + suffix))) throw new PackageError(`${name}${suffix} が置かれなかった`);
    }
    const others = Object.values(SERVICES).flatMap((each) => each.programs).filter((name) => !programs.includes(name));
    for (const name of others) {
      if (existsSync(join(stage, name + suffix))) throw new PackageError(`${service} の 1 組に ${name}${suffix} が入っている`);
    }
    if (web) {
      if (!existsSync(join(web, 'index.html'))) throw new PackageError('--web に index.html が無い');
      cpSync(web, join(stage, 'web'), { recursive: true });
    }
    const names = readdirSync(stage);
    tar(['-czf', archive, ...names], stage);
    cpSync(join(stage, archive), join(target, archive));
  } finally {
    rmSync(stage, { recursive: true, force: true });
  }
  const manifest = { service, revision, platform: process.platform, arch: process.arch, web: Boolean(web), sha256: sha256(join(target, archive)) };
  writeFileSync(join(target, MANIFEST), `${JSON.stringify(manifest, null, 2)}\n`);
  return manifest;
}

export function check({ from, revision, to }) {
  revisionOf(revision);
  const source = resolve(need(from, 'from'));
  const target = resolve(need(to, 'to'));
  if (!existsSync(join(source, MANIFEST))) throw new PackageError(`${source} に ${MANIFEST} が無い`);
  const manifest = JSON.parse(readFileSync(join(source, MANIFEST), 'utf8'));
  serviceOf(manifest.service);
  const archive = archiveOf(manifest.service);
  if (!existsSync(join(source, archive))) throw new PackageError(`${source} に ${archive} が無い`);
  if (manifest.revision !== revision) throw new PackageError(`中身は ${manifest.revision} の物で、${revision} ではない`);
  if (manifest.platform !== process.platform || manifest.arch !== process.arch) throw new PackageError(`中身は ${manifest.platform}/${manifest.arch} 用で、この PC は ${process.platform}/${process.arch}`);
  if (sha256(join(source, archive)) !== manifest.sha256) throw new PackageError(`${archive} が壊れている (SHA-256 が ${MANIFEST} と違う)`);
  if (existsSync(target) && readdirSync(target).length > 0) throw new PackageError(`${target} が空でない (動いている版の上には広げない)`);
  mkdirSync(target, { recursive: true });
  cpSync(join(source, archive), join(target, archive));
  try {
    tar(['-xzf', archive], target);
  } finally {
    rmSync(join(target, archive), { force: true });
  }
  cpSync(join(source, MANIFEST), join(target, MANIFEST));
  return manifest;
}

function freePort() {
  return new Promise((done, failed) => {
    const probe = createServer();
    probe.once('error', failed);
    probe.listen(0, '127.0.0.1', () => {
      const { port } = probe.address();
      probe.close(() => done(port));
    });
  });
}

//呼んだ人の CONCORDIA_* を持ち込まない (本番の PC で動かしても、本番の設定と DB に触れないように)
function cleanEnv() {
  const keep = new Set(['PATH', 'SYSTEMROOT', 'WINDIR', 'TEMP', 'TMP', 'TMPDIR', 'LANG', 'LC_ALL']);
  return Object.fromEntries(Object.entries(process.env).filter(([name]) => keep.has(name.toUpperCase())));
}

function smokeWorker(root, manifest) {
  const run = (args) => spawnSync(join(root, `concordia-worker${suffix}`), args, { env: { ...cleanEnv(), EXCUBITOR_SERVICE_VERSION: manifest.revision }, encoding: 'utf8', timeout: START_LIMIT_MS });
  const version = run(['--version']);
  if (version.status !== 0 || version.stdout.trim() !== `concordia-worker ${manifest.revision}`) throw new PackageError(`版が違う (${version.status}): ${version.stdout}${version.stderr}`);
  const bare = run([]);
  if (bare.status !== 2) throw new PackageError(`設定が無いのに終わり方が違う (${bare.status}): ${bare.stderr}`);
  return { service: manifest.service, version: manifest.revision };
}

export async function smoke({ dir }) {
  const root = resolve(need(dir, 'dir'));
  const manifest = JSON.parse(readFileSync(join(root, MANIFEST), 'utf8'));
  if (manifest.service === 'concordia-worker') return smokeWorker(root, manifest);
  const place = mkdtempSync(join(tmpdir(), 'concordia-smoke-'));
  const port = await freePort();
  const closed = `http://127.0.0.1:${await freePort()}`;	//誰も待っていない口
  const child = spawn(join(root, `concordia${suffix}`), [], {
    cwd: place,
    env: {
      ...cleanEnv(),
      CONCORDIA_MODE: 'org',
      CONCORDIA_PORT: String(port),
      CONCORDIA_DB_PATH: join(place, 'smoke.db'),
      CONCORDIA_DB_CREATE: '1',
      CONCORDIA_SECRET_KEY: randomBytes(32).toString('hex'),
      CONCORDIA_EXCUBITOR_URL: closed,
      CONCORDIA_MEMORIA_URL: closed,
      EXCUBITOR_SERVICE_VERSION: manifest.revision,
      ...(manifest.web ? { CONCORDIA_WEB_DIST: join(root, 'web') } : {}),
    },
    stdio: ['ignore', 'pipe', 'pipe'],
  });
  let log = '';
  child.stdout.on('data', (part) => { log += part; });
  child.stderr.on('data', (part) => { log += part; });
  const ended = new Promise((done) => {
    child.once('error', (error) => done(`起動できない: ${error.message}`));
    child.once('exit', (code, signal) => done(`終わった (${signal ?? code})`));
  });
  let over = null;
  void ended.then((why) => { over = why; });
  const read = (path) => fetch(`http://127.0.0.1:${port}${path}`, { signal: AbortSignal.timeout(5000) });
  try {
    const limit = Date.now() + START_LIMIT_MS;
    let health = null;
    while (!health) {
      if (over) throw new PackageError(`答える前に${over}\n${log}`);
      if (Date.now() > limit) throw new PackageError(`${START_LIMIT_MS / 1000} 秒で答えない\n${log}`);
      const got = await read('/v1/health').catch(() => null);
      if (got?.ok) health = await got.json();
      else await new Promise((done) => setTimeout(done, 200));
    }
    if (health.runtime !== 'native' || health.mode !== 'org' || health.version !== manifest.revision) throw new PackageError(`/v1/health が違う: ${JSON.stringify(health)}`);
    if (manifest.web) {
      const page = await read('/');
      if (page.status !== 200 || !(await page.text()).includes('<div id="root">')) throw new PackageError(`画面が出ない (${page.status})`);
    }
    return health;
  } finally {
    child.kill();
    await ended;
    rmSync(place, { recursive: true, force: true, maxRetries: 10, retryDelay: 200 });
  }
}

const COMMANDS = { make, check, smoke };

if (process.argv[1] && resolve(process.argv[1]) === import.meta.filename) {
  try {
    const options = Object.fromEntries(['build', 'revision', 'out', 'web', 'config', 'service', 'from', 'to', 'dir'].map((name) => [name, { type: 'string' }]));
    const { values, positionals } = parseArgs({ options, allowPositionals: true });
    const command = positionals.length === 1 && Object.hasOwn(COMMANDS, positionals[0]) ? COMMANDS[positionals[0]] : null;
    if (!command) throw new PackageError('使い方: node native/tools/package.mjs make|check|smoke (このファイルの先頭を見る)');
    console.log(JSON.stringify(await command(values)));
  } catch (error) {
    console.error(`package: ${error instanceof PackageError || error.code?.startsWith?.('ERR_PARSE_ARGS') ? error.message : error.stack}`);
    process.exit(1);
  }
}
