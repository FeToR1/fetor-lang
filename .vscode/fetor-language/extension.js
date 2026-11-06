'use strict';

const vscode = require('vscode');
const { FetorAdapter } = require('./debug/adapter');

function activate(context) {
    context.subscriptions.push(vscode.debug.registerDebugAdapterDescriptorFactory('fetor', {
        createDebugAdapterDescriptor() {
            return new vscode.DebugAdapterInlineImplementation(new FetorAdapter());
        }
    }));
    context.subscriptions.push(vscode.debug.registerDebugConfigurationProvider('fetor', {
        provideDebugConfigurations() {
            return [{ type: 'fetor', request: 'launch', name: 'FETOR: source',
                source: '${file}', cwd: '${workspaceFolder}', stopOnEntry: true }];
        },
        resolveDebugConfiguration(folder, config) {
            if (!config.type) Object.assign(config, { type: 'fetor', request: 'launch', name: 'FETOR: source' });
            config.cwd ||= folder?.uri.fsPath;
            if (!config.source && !config.sources && !config.program) {
                const editor = vscode.window.activeTextEditor;
                if (editor?.document.languageId === 'fetor') config.source = editor.document.uri.fsPath;
                else {
                    vscode.window.showErrorMessage('Open a .fed file or select a FETOR binary configuration.');
                    return undefined;
                }
            }
            return config;
        }
    }));
}

module.exports = { activate };
