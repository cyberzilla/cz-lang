const vscode = require('vscode');
const cp = require('child_process');

function runCz(args) {
  const ed = vscode.window.activeTextEditor;
  if (!ed) return;
  const term = vscode.window.createTerminal('Cz-lang');
  term.show();
  term.sendText(`cz ${args} "${ed.document.fileName}"`);
}

function activate(context) {
  context.subscriptions.push(
    vscode.commands.registerCommand('cz.runFile', () => runCz('run')),
    vscode.commands.registerCommand('cz.previewFile', () => runCz('preview')),
    vscode.commands.registerCommand('cz.designFile', () => runCz('design'))
  );
  // Minimal stdio LSP hook hint (compatible with `cz lsp`)
  const out = vscode.window.createOutputChannel('Cz-lang');
  out.appendLine('Cz-lang extension activated (LSP command: `cz lsp`).');
  context.subscriptions.push(out);
}

function deactivate() {}
module.exports = { activate, deactivate };
