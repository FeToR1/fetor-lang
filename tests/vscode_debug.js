'use strict';

const assert = require('node:assert/strict');
const path = require('node:path');
const { FetorAdapter } = require('../.vscode/fetor-language/debug/adapter');
const { InspectorBridge, quote, execute } = require('../.vscode/fetor-language/debug/bridge');

const root = path.resolve(__dirname, '..');
const executable = process.argv[2] && path.resolve(process.argv[2]);

class Client {
    constructor(adapter) {
        this.adapter = adapter;
        this.seq = 1;
        this.responses = new Map();
        this.events = [];
        this.waiters = [];
        adapter.onDidSendMessage(message => {
            if (message.type === 'response') {
                const handler = this.responses.get(message.request_seq);
                this.responses.delete(message.request_seq);
                if (message.success) handler.resolve(message.body);
                else handler.reject(new Error(message.message));
            } else {
                const index = this.waiters.findIndex(item => item.event === message.event);
                if (index >= 0) this.waiters.splice(index, 1)[0].resolve(message.body);
                else this.events.push(message);
            }
        });
    }
    request(command, args = {}) {
        const seq = this.seq++;
        return new Promise((resolve, reject) => {
            this.responses.set(seq, { resolve, reject });
            this.adapter.handleMessage({ seq, type: 'request', command, arguments: args });
        });
    }
    event(event) {
        const index = this.events.findIndex(item => item.event === event);
        if (index >= 0) return Promise.resolve(this.events.splice(index, 1)[0].body);
        return new Promise(resolve => this.waiters.push({ event, resolve }));
    }
}

async function session(hold, body) {
    const adapter = new FetorAdapter((config, output, signal) => InspectorBridge.start({
        command: executable, args: [hold ? '--ide-fake-hold' : '--ide-fake'], cwd: root, timeout: 3000
    }, output, signal));
    const client = new Client(adapter);
    try {
        const capabilities = await client.request('initialize', { linesStartAt1: true, columnsStartAt1: true });
        assert.equal(capabilities.supportsEvaluateForHovers, true);
        await client.request('launch', { cwd: root, stopOnEntry: !hold });
        await client.event('initialized');
        await body(client);
    } finally {
        await client.request('disconnect');
        adapter.dispose();
    }
}

async function variables(client, frameId = 1) {
    const { scopes } = await client.request('scopes', { frameId });
    assert.deepEqual(scopes.map(item => item.name), ['Locals', 'Arguments', 'Registers']);
    return client.request('variables', { variablesReference: scopes[0].variablesReference });
}

async function main() {
    assert.equal(quote('C:\\some path\\"file'), '"C:\\\\some path\\\\\\"file"');
    assert.throws(() => quote('bad\ncommand'));
    await assert.rejects(InspectorBridge.start({ command: path.join(root, 'missing-inspector'), args: [], cwd: root }, () => {}));
    const abort = new AbortController();
    const compiling = execute(process.execPath, ['-e', 'setTimeout(() => {}, 10000)'],
        root, () => {}, abort.signal, 2000);
    abort.abort();
    await assert.rejects(compiling);

    await session(false, async client => {
        const source = { path: path.join(root, 'examples/debug/main.fed') };
        const { breakpoints } = await client.request('setBreakpoints', { source,
            breakpoints: [{ line: 2 }, { line: 5 }, { line: 6, condition: 'x > 0' }] });
        assert.deepEqual(breakpoints.map(point => point.verified), [false, true, false]);
        await client.request('configurationDone');
        assert.equal((await client.event('stopped')).reason, 'entry');
        let stack = await client.request('stackTrace');
        assert.equal(stack.stackFrames[0].line, 3);
        assert.equal(stack.stackFrames[0].name, 'main() as int');
        assert.equal(stack.stackFrames[0].source.path, source.path);
        let locals = (await variables(client)).variables;
        assert.equal(locals.find(item => item.name === 'x').value, '<may be uninitialized>');
        assert.equal(locals.find(item => item.name === 'huge').value, '18446744073709551615');
        const matrix = locals.find(item => item.name === 'matrix');
        assert.equal(matrix.value, '[[1, 2], [3, 4]]');
        const rows = (await client.request('variables', { variablesReference: matrix.variablesReference })).variables;
        assert.equal(rows[1].value, '[3, 4]');
        const cells = (await client.request('variables', { variablesReference: rows[1].variablesReference, start: 1, count: 1 })).variables;
        assert.equal(cells[0].name, '[1]');
        assert.equal(cells[0].value, '4');
        assert.equal(cells[0].type, 'int');
        assert.equal(cells[0].memoryReference, 'Data:0x828');
        const memory = await client.request('readMemory', { memoryReference: cells[0].memoryReference, count: 8 });
        assert.equal(Buffer.from(memory.data, 'base64').toString('hex'), '0000000000000004');
        await assert.rejects(client.request('readMemory', { memoryReference: 'Data:0xffff', count: 8 }), /outside/);
        const nested = locals.find(item => item.name === 'nested');
        const inner = (await client.request('variables', { variablesReference: nested.variablesReference })).variables;
        assert.equal(inner[0].value, '[7, 8]');
        assert.equal(inner[1].value, 'null');
        assert.equal(inner[1].variablesReference, 0);
        assert.equal((await client.request('evaluate', { expression: 'matrix[1][1]', frameId: 1 })).result, '4');
        await assert.rejects(client.request('evaluate', { expression: 'matrix[9]' }), /out of range/);
        await client.request('next');
        await client.event('stopped');
        await assert.rejects(client.request('variables', { variablesReference: matrix.variablesReference }), /Stale/);
        stack = await client.request('stackTrace');
        assert.equal(stack.stackFrames[0].line, 4);
        assert.equal((await client.request('evaluate', { expression: 'x' })).result, '20');
        await client.request('next');
        await client.event('stopped');
        assert.equal((await client.request('evaluate', { expression: 'x' })).result, '42');
        await client.request('setBreakpoints', { source, breakpoints: [] });
        await client.request('continue');
        await client.event('terminated');
        assert(client.events.some(message => message.event === 'output' && message.body.output.includes('42')));
    });

    await session(false, async client => {
        await client.request('configurationDone');
        await client.event('stopped');
        await client.request('stepIn');
        await client.event('stopped');
        assert.equal((await client.request('stackTrace')).stackFrames[0].line, 4);
        await client.request('stepOut');
        await client.event('terminated');
    });

    await session(true, async client => {
        await client.request('configurationDone');
        await client.event('continued');
        await client.request('pause');
        assert.equal((await client.event('stopped')).reason, 'pause');
        assert.equal((await client.request('stackTrace')).stackFrames[0].line, 3);
    });
    await session(true, async client => {
        await client.request('configurationDone');
        await client.event('continued');
        // finally disconnects while a run request is still waiting for a stop.
    });
    console.log('VS Code adapter: variables, arrays, watches, steps, breakpoints, pause and disconnect passed');
}

module.exports = { Client };
if (require.main === module) main().catch(error => { console.error(error); process.exitCode = 1; });
