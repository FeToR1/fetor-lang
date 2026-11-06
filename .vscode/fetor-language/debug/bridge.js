'use strict';

const { spawn } = require('node:child_process');
const readline = require('node:readline');
const fs = require('node:fs/promises');
const path = require('node:path');

function quote(value) {
    const text = String(value);
    if (/[\r\n\0]/.test(text)) throw new Error('A command argument contains a line break or NUL');
    return '"' + text.replace(/\\/g, '\\\\').replace(/"/g, '\\"') + '"';
}

class InspectorBridge {
    static async start(options, output, signal) {
        const bridge = new InspectorBridge(options, output, signal);
        try {
            await bridge.ready;
            return bridge;
        } catch (error) {
            bridge.child.kill();
            throw error;
        }
    }

    constructor({ command, args, cwd, timeout = 90000 }, output, signal) {
        this.queue = Promise.resolve();
        this.exited = false;
        this.ready = new Promise((resolve, reject) => {
            this.resolveReady = resolve;
            this.rejectReady = reject;
        });
        this.child = spawn(command, args, { cwd, windowsHide: true, stdio: ['pipe', 'pipe', 'pipe'] });
        this.exit = new Promise(resolve => { this.resolveExit = resolve; });
        const timer = setTimeout(() => this.fail(new Error('Inspector startup timed out')), timeout + 10000);
        this.child.once('error', error => this.fail(error));
        this.child.stdin.on('error', error => this.fail(error));
        this.child.stderr.setEncoding('utf8');
        this.child.stderr.on('data', text => output(text, 'stderr'));
        const lines = readline.createInterface({ input: this.child.stdout, crlfDelay: Infinity });
        lines.on('line', line => {
            try {
                const record = JSON.parse(line);
                if (record.event === 'ready') {
                    clearTimeout(timer);
                    this.resolveReady();
                } else if (record.event === 'output') output(record.output, 'stdout');
                else if (this.pending) {
                    const pending = this.pending;
                    this.pending = undefined;
                    clearTimeout(pending.timer);
                    if (record.error) pending.reject(new Error(record.error));
                    else pending.resolve(record.result);
                } else throw new Error('Unexpected inspector response');
            } catch (error) { this.fail(error); }
        });
        this.child.once('close', (code, reason) => {
            clearTimeout(timer);
            this.exited = true;
            signal?.removeEventListener('abort', abort);
            this.fail(new Error(`Inspector closed (${reason || code})`));
            this.resolveExit();
        });
        const abort = () => this.child.kill();
        if (signal?.aborted) abort();
        else signal?.addEventListener('abort', abort, { once: true });
    }

    fail(error) {
        this.rejectReady(error);
        if (this.pending) {
            clearTimeout(this.pending.timer);
            this.pending.reject(error);
            this.pending = undefined;
        }
        if (!this.exited) this.child.kill();
    }

    request(command) {
        const result = this.queue.then(() => new Promise((resolve, reject) => {
            if (this.exited) { reject(new Error('Inspector is closed')); return; }
            this.pending = { resolve, reject, timer: setTimeout(() => {
                this.fail(new Error('Inspector command timed out'));
            }, 600000) };
            this.child.stdin.write(command + '\n');
        }));
        this.queue = result.catch(() => {});
        return result;
    }

    interrupt() {
        if (!this.exited) this.child.stdin.write('interrupt\n');
    }

    close() {
        this.closing ||= this.shutdown();
        return this.closing;
    }

    async shutdown() {
        if (this.exited) return;
        const timer = setTimeout(() => this.child.kill(), 5000);
        this.interrupt();
        this.request('quit').then(() => this.child.stdin.end()).catch(() => {});
        await this.exit;
        clearTimeout(timer);
    }
}

function execute(command, args, cwd, output, signal, timeout) {
    return new Promise((resolve, reject) => {
        const child = spawn(command, args, { cwd, windowsHide: true,
            detached: process.platform !== 'win32' });
        const stop = () => {
            if (!child.pid) return;
            if (process.platform === 'win32') {
                const killer = spawn('taskkill', ['/pid', String(child.pid), '/t', '/f'],
                    { windowsHide: true, stdio: 'ignore' });
                killer.on('error', () => child.kill());
            } else {
                try { process.kill(-child.pid, 'SIGTERM'); } catch { child.kill(); }
            }
        };
        const timer = setTimeout(stop, timeout);
        const cleanup = () => { clearTimeout(timer); signal?.removeEventListener('abort', stop); };
        if (signal?.aborted) stop();
        else signal?.addEventListener('abort', stop, { once: true });
        child.stdout.setEncoding('utf8');
        child.stderr.setEncoding('utf8');
        child.stdout.on('data', text => output(text, 'console'));
        child.stderr.on('data', text => output(text, 'stderr'));
        child.once('error', error => { cleanup(); reject(error); });
        child.once('close', code => {
            cleanup();
            if (code === 0) resolve();
            else reject(new Error(`${path.basename(command)} failed (${code}); see Debug Console`));
        });
    });
}

async function launch(config, output, signal) {
    const cwd = path.resolve(config.cwd || '.');
    const absolute = value => path.resolve(cwd, value);
    const suffix = process.platform === 'win32' ? '.exe' : '';
    const inspector = absolute(config.inspector || `build/bin/fetor-inspect${suffix}`);
    const compiler = absolute(config.compiler || `build/bin/fetor${suffix}`);
    const python = config.python || 'python';
    const bridge = absolute(config.bridge || '.vscode/vm.py');
    const sources = config.sources || (config.source ? [config.source] : []);
    if (sources.length && config.program) throw new Error('Use source/sources or a prebuilt program');
    let binary = absolute(config.program || 'build/vm/current.ptptb');
    if (sources.length) {
        await fs.access(compiler).catch(() => { throw new Error('Build FETOR first: cmake --build build --parallel'); });
        await fs.mkdir(absolute('build/vm'), { recursive: true });
        const assembly = absolute('build/vm/debug.asm');
        output('Compiling FETOR source...\n', 'console');
        await execute(compiler, ['--asm', assembly, ...sources.map(absolute)], cwd, output, signal, 30000);
        await execute(python, ['-B', bridge, 'assemble', assembly], cwd, output, signal, 150000);
    }
    await fs.access(inspector).catch(() => { throw new Error('Build fetor-inspect first: cmake --build build --parallel'); });
    const timeout = config.timeout ?? 90;
    const args = ['--ide', '--timeout', String(timeout), '--source-root', absolute(config.sourceRoot || '.'),
        '--python', python, '--bridge', bridge];
    if (config.input) args.push('--input', absolute(config.input));
    if (config.stepLimit) args.push('--step-limit', String(config.stepLimit));
    args.push(binary);
    return InspectorBridge.start({ command: inspector, args, cwd, timeout: timeout * 1000 }, output, signal);
}

module.exports = { InspectorBridge, launch, quote, execute };
