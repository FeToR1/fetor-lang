'use strict';

const { EventEmitter } = require('node:events');
const path = require('node:path');
const { launch, quote } = require('./bridge');

class FetorAdapter {
    constructor(createBackend = launch) {
        this.createBackend = createBackend;
        this.messages = new EventEmitter();
        this.onDidSendMessage = listener => {
            this.messages.on('message', listener);
            return { dispose: () => this.messages.off('message', listener) };
        };
        this.seq = 1;
        this.queue = Promise.resolve();
        this.references = new Map();
        this.nextReference = 1;
        this.abort = new AbortController();
        this.frames = [];
        this.running = false;
        this.ended = false;
    }

    send(message) { this.messages.emit('message', { seq: this.seq++, ...message }); }
    event(event, body = {}) { this.send({ type: 'event', event, body }); }
    response(request, body = {}, error) {
        this.send({ type: 'response', request_seq: request.seq, command: request.command,
            success: !error, ...(error ? { message: error.message } : { body }) });
    }

    handleMessage(request) {
        if (request.type !== 'request') return;
        const process = async () => {
            try {
                const body = await this.handle(request.command, request.arguments || {});
                this.response(request, body);
                if (request.command === 'launch' && !this.ended) this.event('initialized');
            } catch (error) { this.response(request, undefined, error); }
        };
        if (['pause', 'disconnect', 'terminate'].includes(request.command)) void process();
        else this.queue = this.queue.then(process);
    }

    stopped() {
        if (!this.bridge || this.running || this.ended) throw new Error('The program is not stopped');
    }
    reference(value) {
        const id = this.nextReference++;
        this.references.set(id, value);
        return id;
    }
    variable(item) {
        return { name: item.name, value: item.value, type: item.type,
            variablesReference: item.reference ? this.reference({ array: item.reference }) : 0,
            ...(item.reference ? { indexedVariables: item.size } : {}),
            ...(item.address ? { memoryReference: `Data:${item.address}` } : {}) };
    }
    finish() {
        if (this.ended) return;
        this.ended = true;
        this.event('terminated');
    }
    execute(command, reason) {
        if (this.running) throw new Error('The program is already running');
        this.running = true;
        this.references.clear();
        this.frames = [];
        this.event('continued', { threadId: 1, allThreadsContinued: true });
        void this.bridge.request(command).then(result => {
            this.running = false;
            if (this.ended) return;
            if (result.finished) {
                this.finish();
                void this.bridge.close();
            } else this.event('stopped', { reason: this.paused ? 'pause' : reason, threadId: 1, allThreadsStopped: true });
            this.paused = false;
        }).catch(error => {
            this.running = false;
            if (!this.ended) {
                this.event('output', { output: error.message + '\n', category: 'stderr' });
                this.event('stopped', { reason: 'exception', description: error.message,
                    threadId: 1, allThreadsStopped: true });
            }
        });
    }
    async stack() {
        this.stopped();
        if (!this.frames.length) this.frames = await this.bridge.request('stack');
        return this.frames;
    }
    async handle(command, args) {
        switch (command) {
            case 'initialize':
                this.linesFromOne = args.linesStartAt1 !== false;
                this.columnsFromOne = args.columnsStartAt1 !== false;
                return { supportsConfigurationDoneRequest: true, supportsEvaluateForHovers: true,
                    supportsTerminateRequest: true, supportsSteppingGranularity: true,
                    supportsReadMemoryRequest: true };
            case 'launch':
                this.config = args;
                this.root = path.resolve(args.cwd || '.', args.sourceRoot || '.');
                this.bridge = await this.createBackend(args, (output, category) =>
                    this.event('output', { output, category }), this.abort.signal);
                void this.bridge.exit.then(() => this.finish());
                return {};
            case 'setBreakpoints': {
                if (!this.bridge) throw new Error('The inspector is not ready');
                if (this.running) throw new Error('Pause the program before changing breakpoints');
                const requested = args.breakpoints || [];
                const valid = requested.map((point, i) => ({ point, i })).filter(({ point }) =>
                    !point.condition && !point.hitCondition && !point.logMessage);
                const lines = valid.map(({ point }) => point.line + (this.linesFromOne ? 0 : 1));
                const points = await this.bridge.request(`breakpoints ${quote(args.source.path)} ${lines.join(' ')}`);
                const result = requested.map(point => ({ verified: false, line: point.line, source: args.source,
                    message: 'Conditional breakpoints and logpoints are not supported' }));
                valid.forEach(({ point, i }, index) => { result[i] = { ...points[index], line: point.line, source: args.source }; });
                return { breakpoints: result };
            }
            case 'setExceptionBreakpoints': return {};
            case 'configurationDone':
                this.execute(this.config.stopOnEntry === false ? 'run' : 'start',
                    this.config.stopOnEntry === false ? 'breakpoint' : 'entry');
                return {};
            case 'threads': return { threads: this.ended ? [] : [{ id: 1, name: 'FETOR VM' }] };
            case 'stackTrace': {
                const frames = await this.stack();
                const start = args.startFrame || 0;
                const end = args.levels ? start + args.levels : frames.length;
                return { stackFrames: frames.slice(start, end).map(frame => ({ id: frame.id, name: frame.name,
                    source: { path: path.resolve(this.root, frame.file.replace(/\\/g, '/')), name: path.basename(frame.file) },
                    line: Math.max(frame.line, 1) - (this.linesFromOne ? 0 : 1),
                    column: Math.max(frame.column, 1) - (this.columnsFromOne ? 0 : 1),
                    instructionPointerReference: `Code:${frame.pc}` })), totalFrames: frames.length };
            }
            case 'scopes': {
                const frames = await this.stack();
                if (!frames.some(frame => frame.id === args.frameId)) throw new Error('Stale frame');
                const scopes = [
                    { name: 'Locals', presentationHint: 'locals', expensive: false,
                        variablesReference: this.reference({ frame: args.frameId, scope: 'locals' }) },
                    { name: 'Arguments', presentationHint: 'arguments', expensive: false,
                        variablesReference: this.reference({ frame: args.frameId, scope: 'args' }) }
                ];
                if (args.frameId === 1) scopes.push({ name: 'Registers', expensive: false,
                    variablesReference: this.reference({ registers: true }) });
                return { scopes };
            }
            case 'variables': {
                this.stopped();
                const ref = this.references.get(args.variablesReference);
                if (!ref) throw new Error('Stale variable reference');
                if (ref.registers) return { variables: (await this.bridge.request('registers'))
                    .map(item => ({ ...item, variablesReference: 0 })) };
                const query = ref.array ? `children ${ref.array} ${args.start || 0} ${args.count || 8192}`
                    : `variables ${ref.frame} ${ref.scope}`;
                return { variables: (await this.bridge.request(query)).map(item => this.variable(item)) };
            }
            case 'evaluate': {
                await this.stack();
                const item = this.variable(await this.bridge.request(
                    `evaluate ${args.frameId || 1} ${quote(args.expression.trim())}`));
                return { result: item.value, type: item.type, variablesReference: item.variablesReference,
                    ...(item.indexedVariables !== undefined ? { indexedVariables: item.indexedVariables } : {}),
                    ...(item.memoryReference ? { memoryReference: item.memoryReference } : {}) };
            }
            case 'readMemory': {
                this.stopped();
                const parts = args.memoryReference.split(':');
                const bank = parts.length === 2 ? parts[0] : 'Data';
                const address = Number(parts.at(-1)) + (args.offset || 0);
                if (!['Data', 'Code', 'Constants'].includes(bank) || !Number.isInteger(address) ||
                    !Number.isInteger(args.count) || address < 0 || args.count < 0 || address + args.count > 65536)
                    throw new Error('Memory range is outside its bank');
                const hex = await this.bridge.request(`memory ${bank} ${address} ${args.count}`);
                return { address: '0x' + address.toString(16), data: Buffer.from(hex, 'hex').toString('base64') };
            }
            case 'continue':
                this.stopped(); this.execute('run', 'breakpoint'); return { allThreadsContinued: true };
            case 'next': case 'stepIn': case 'stepOut':
                this.stopped(); this.execute(args.granularity === 'instruction' ? 'step' : command, 'step'); return {};
            case 'pause':
                this.paused = true;
                this.bridge?.interrupt(); return {};
            case 'disconnect': case 'terminate':
                this.finish();
                if (this.bridge) await this.bridge.close();
                else this.abort.abort();
                return {};
            default: throw new Error(`Unsupported request: ${command}`);
        }
    }
    dispose() {
        this.ended = true;
        if (this.bridge) void this.bridge.close();
        else this.abort.abort();
        this.messages.removeAllListeners();
    }
}

module.exports = { FetorAdapter };
