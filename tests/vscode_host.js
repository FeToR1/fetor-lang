// Run by VS Code's extension test host, not by the default local CTest suite.
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const vscode = require('vscode');

exports.run = async function () {
    const folder = vscode.workspace.workspaceFolders[0];
    const root = folder.uri.fsPath;
    const log = fs.createWriteStream(path.join(root, 'build/lab4/vscode-host.jsonl'));
    const stops = [];
    let waiter;
    let finish;
    const terminated = new Promise(resolve => { finish = resolve; });
    const tracker = vscode.debug.registerDebugAdapterTrackerFactory('fetor', {
        createDebugAdapterTracker() {
            return { onDidSendMessage(message) {
                log.write(JSON.stringify(message) + '\n');
                if (message.type === 'event' && message.event === 'terminated') finish();
                if (message.type === 'event' && message.event === 'stopped') {
                    if (waiter) { const resolve = waiter; waiter = undefined; resolve(); }
                    else stops.push(message);
                }
            } };
        }
    });
    const stopped = () => stops.length ? (stops.shift(), Promise.resolve()) :
        new Promise(resolve => { waiter = resolve; });
    const source = vscode.Uri.file(path.join(root, 'tests/fixtures/lab4_input.fed'));
    const point = new vscode.SourceBreakpoint(new vscode.Location(source, new vscode.Position(4, 0)));
    vscode.debug.addBreakpoints([point]);
    let session;
    const timeout = setTimeout(() => { throw new Error('VS Code integration test timed out'); }, 240000);
    try {
        assert.equal(await vscode.debug.startDebugging(folder, {
            type: 'fetor', request: 'launch', name: 'FETOR integration', cwd: root,
            source: source.fsPath, input: 'tests/fixtures/lab4_input.txt', stopOnEntry: true
        }), true);
        session = vscode.debug.activeDebugSession;
        assert(session);
        await stopped();
        let stack = await session.customRequest('stackTrace', { threadId: 1 });
        assert.equal(stack.stackFrames[0].line, 3);
        const scopes = await session.customRequest('scopes', { frameId: stack.stackFrames[0].id });
        const locals = await session.customRequest('variables', { variablesReference: scopes.scopes[0].variablesReference });
        assert.equal(locals.variables[0].value, '<may be uninitialized>');
        await session.customRequest('next', { threadId: 1 }); await stopped();
        assert.equal((await session.customRequest('evaluate', { expression: 'x', context: 'watch' })).result, '41');
        await session.customRequest('next', { threadId: 1 }); await stopped();
        stack = await session.customRequest('stackTrace', { threadId: 1 });
        assert.equal(stack.stackFrames[0].line, 5);
        assert.equal((await session.customRequest('evaluate', { expression: 'x', context: 'hover' })).result, '42');
        await session.customRequest('continue', { threadId: 1 });
        await terminated;
        console.log('VS Code host: extension activation, source build, breakpoints, variables, Watch and steps passed');
    } finally {
        clearTimeout(timeout);
        if (session) await vscode.debug.stopDebugging(session);
        vscode.debug.removeBreakpoints([point]);
        tracker.dispose();
        log.end();
    }
};
