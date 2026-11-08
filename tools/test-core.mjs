import { spawnSync } from 'node:child_process';
import { mkdirSync } from 'node:fs';
import { resolve } from 'node:path';
const compiler = process.env.CXX || 'g++';
const output = resolve(process.env.TARON_TEST_ROOT || '.build');
mkdirSync(output, { recursive: true });
const executable = resolve(output, process.platform === 'win32' ? 'core-test.exe' : 'core-test');
const args = [ ...(process.env.CXX_IS_ZIG === '1' ? ['c++'] : []),
  '-std=c++17', '-UNDEBUG', '-Wall', '-Wextra', '-Werror', '-O1', 'test/core_test.cpp', '-o', executable ];
const build = spawnSync(compiler,args,{stdio:'inherit',timeout:180000});
if(build.error) { console.error(build.error.message);process.exit(1); }
if(build.status!==0) process.exit(build.status || 1);
const run=spawnSync(executable,[],{stdio:'inherit',timeout:30000});
if(run.error) console.error(run.error.message);
process.exit(run.status ?? 1);
