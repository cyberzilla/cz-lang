const vscode = require('vscode');
const cp = require('child_process');

let client = null;
let diagCollection = null;
let output = null;

function getCompilerPath() {
  const cfg = vscode.workspace.getConfiguration('cz');
  return cfg.get('compilerPath', 'cz') || 'cz';
}

class CzLspClient {
  constructor(binPath, out, diags) {
    this.binPath = binPath;
    this.out = out;
    this.diags = diags;
    this.proc = null;
    this.buf = Buffer.alloc(0);
    this.nextId = 1;
    this.pending = new Map();
    this.started = false;
  }

  start() {
    this.proc = cp.spawn(this.binPath, ['lsp'], { stdio: ['pipe', 'pipe', 'pipe'] });
    this.proc.stdout.on('data', (chunk) => this._onData(chunk));
    this.proc.stderr.on('data', (chunk) => this.out.append(chunk.toString()));
    this.proc.on('error', (err) => {
      this.out.appendLine(`[cz-lsp] gagal dijalankan ('${this.binPath}'): ${err.message}`);
      this._rejectAll(err);
    });
    this.proc.on('exit', (code) => {
      this.out.appendLine(`[cz-lsp] berhenti (exit=${code})`);
      this._rejectAll(new Error(`cz lsp exited (${code})`));
      this.started = false;
    });
    const rootUri = vscode.workspace.workspaceFolders?.[0]?.uri?.toString() || null;
    return this.request('initialize', { processId: process.pid, rootUri, capabilities: {} })
      .then(() => { this.started = true; })
      .catch((err) => this.out.appendLine(`[cz-lsp] initialize gagal: ${err.message}`));
  }

  _rejectAll(err) {
    for (const [, entry] of this.pending) entry.reject(err);
    this.pending.clear();
  }

  _send(msg) {
    if (!this.proc || !this.proc.stdin || this.proc.stdin.destroyed) return;
    const body = Buffer.from(JSON.stringify(msg), 'utf8');
    const hdr = Buffer.from(`Content-Length: ${body.length}\r\n\r\n`, 'ascii');
    this.proc.stdin.write(Buffer.concat([hdr, body]));
  }

  notify(method, params) {
    this._send({ jsonrpc: '2.0', method, params });
  }

  request(method, params) {
    const id = this.nextId++;
    return new Promise((resolve, reject) => {
      this.pending.set(id, { resolve, reject });
      this._send({ jsonrpc: '2.0', id, method, params });
    });
  }

  _onData(chunk) {
    this.buf = Buffer.concat([this.buf, chunk]);
    for (;;) {
      const sep = this.buf.indexOf('\r\n\r\n');
      if (sep < 0) break;
      const hdr = this.buf.slice(0, sep).toString('ascii');
      const m = /Content-Length:\s*(\d+)/i.exec(hdr);
      if (!m) { this.buf = this.buf.slice(sep + 4); continue; }
      const len = parseInt(m[1], 10);
      if (this.buf.length < sep + 4 + len) break;
      const raw = this.buf.slice(sep + 4, sep + 4 + len).toString('utf8');
      this.buf = this.buf.slice(sep + 4 + len);
      let msg;
      try { msg = JSON.parse(raw); } catch { continue; }
      if (msg.method === 'textDocument/publishDiagnostics' && msg.params) {
        this._applyDiagnostics(msg.params);
      } else if (typeof msg.id === 'number' && this.pending.has(msg.id)) {
        const entry = this.pending.get(msg.id);
        this.pending.delete(msg.id);
        if (msg.error) entry.reject(new Error(msg.error.message || 'LSP error'));
        else entry.resolve(msg.result);
      }
    }
  }

  _applyDiagnostics(params) {
    if (!params.uri) return;
    const uri = vscode.Uri.parse(params.uri);
    const items = (params.diagnostics || []).map((d) => {
      const r = new vscode.Range(
        d.range.start.line, d.range.start.character,
        d.range.end.line, d.range.end.character
      );
      const sev = d.severity === 2 ? vscode.DiagnosticSeverity.Warning : vscode.DiagnosticSeverity.Error;
      const diag = new vscode.Diagnostic(r, d.message || '', sev);
      if (d.code) diag.code = d.code;
      diag.source = 'cz';
      return diag;
    });
    this.diags.set(uri, items);
  }

  stop() {
    if (!this.proc) return;
    try { this._send({ jsonrpc: '2.0', id: this.nextId++, method: 'shutdown' }); } catch {}
    try { this.proc.kill(); } catch {}
    this.proc = null;
    this.started = false;
  }
}

function toRange(r) {
  return new vscode.Range(r.start.line, r.start.character, r.end.line, r.end.character);
}

function runCz(args) {
  const ed = vscode.window.activeTextEditor;
  if (!ed) return;
  const term = vscode.window.createTerminal('Cz-lang');
  term.show();
  const bin = getCompilerPath();
  term.sendText(`"${bin}" ${args} "${ed.document.fileName}"`);
}

function isCzDoc(doc) {
  return doc && (doc.languageId === 'cz' || doc.languageId === 'czi');
}

function startClient() {
  if (client) client.stop();
  client = new CzLspClient(getCompilerPath(), output, diagCollection);
  client.start().then(() => {
    for (const doc of vscode.workspace.textDocuments) {
      if (isCzDoc(doc)) {
        client.notify('textDocument/didOpen', {
          textDocument: { uri: doc.uri.toString(), languageId: doc.languageId, version: doc.version, text: doc.getText() }
        });
      }
    }
  });
}

function activate(context) {
  output = vscode.window.createOutputChannel('Cz-lang');
  diagCollection = vscode.languages.createDiagnosticCollection('cz');
  const selector = [{ language: 'cz' }, { language: 'czi' }];

  context.subscriptions.push(
    output,
    diagCollection,
    vscode.commands.registerCommand('cz.runFile', () => runCz('run')),
    vscode.commands.registerCommand('cz.buildFile', () => runCz('build')),
    vscode.commands.registerCommand('cz.fmtFile', () => runCz('fmt')),
    vscode.commands.registerCommand('cz.previewFile', () => runCz('preview')),
    vscode.commands.registerCommand('cz.designFile', () => runCz('design')),
    vscode.commands.registerCommand('cz.restartLsp', () => startClient()),

    vscode.workspace.onDidOpenTextDocument((doc) => {
      if (client && isCzDoc(doc)) {
        client.notify('textDocument/didOpen', {
          textDocument: { uri: doc.uri.toString(), languageId: doc.languageId, version: doc.version, text: doc.getText() }
        });
      }
    }),
    vscode.workspace.onDidChangeTextDocument((ev) => {
      if (client && isCzDoc(ev.document)) {
        client.notify('textDocument/didChange', {
          textDocument: { uri: ev.document.uri.toString(), version: ev.document.version },
          contentChanges: [{ text: ev.document.getText() }]
        });
      }
    }),
    vscode.workspace.onDidSaveTextDocument((doc) => {
      if (client && isCzDoc(doc)) {
        client.notify('textDocument/didSave', {
          textDocument: { uri: doc.uri.toString() },
          text: doc.getText()
        });
      }
    }),
    vscode.workspace.onDidCloseTextDocument((doc) => {
      if (isCzDoc(doc)) diagCollection.delete(doc.uri);
    }),

    vscode.languages.registerCompletionItemProvider(selector, {
      async provideCompletionItems() {
        if (!client || !client.started) return [];
        const res = await client.request('textDocument/completion', {});
        return (res || []).map((it) => new vscode.CompletionItem(it.label, vscode.CompletionItemKind.Keyword));
      }
    }, '.', ':'),

    vscode.languages.registerHoverProvider(selector, {
      async provideHover(doc, pos) {
        if (!client || !client.started) return null;
        const res = await client.request('textDocument/hover', {
          textDocument: { uri: doc.uri.toString() },
          position: { line: pos.line, character: pos.character }
        });
        if (!res || !res.contents) return null;
        const text = typeof res.contents === 'string' ? res.contents : (res.contents.value || '');
        return new vscode.Hover(new vscode.MarkdownString(text));
      }
    }),

    vscode.languages.registerDefinitionProvider(selector, {
      async provideDefinition(doc, pos) {
        if (!client || !client.started) return null;
        const res = await client.request('textDocument/definition', {
          textDocument: { uri: doc.uri.toString() },
          position: { line: pos.line, character: pos.character }
        });
        if (!res || !res.uri || !res.range) return null;
        return new vscode.Location(vscode.Uri.parse(res.uri), toRange(res.range));
      }
    }),

    vscode.languages.registerRenameProvider(selector, {
      async provideRenameEdits(doc, pos, newName) {
        if (!client || !client.started) return null;
        const res = await client.request('textDocument/rename', {
          textDocument: { uri: doc.uri.toString() },
          position: { line: pos.line, character: pos.character },
          newName
        });
        if (!res || !res.changes) return null;
        const edit = new vscode.WorkspaceEdit();
        for (const [uriStr, edits] of Object.entries(res.changes)) {
          const uri = vscode.Uri.parse(uriStr);
          for (const e of edits) edit.replace(uri, toRange(e.range), e.newText);
        }
        return edit;
      }
    }),

    vscode.languages.registerDocumentSymbolProvider(selector, {
      async provideDocumentSymbols(doc) {
        if (!client || !client.started) return [];
        const res = await client.request('textDocument/documentSymbol', {
          textDocument: { uri: doc.uri.toString() }
        });
        return (res || []).map((s) => new vscode.SymbolInformation(
          s.name, s.kind === 12 ? vscode.SymbolKind.Function : vscode.SymbolKind.Struct,
          '', new vscode.Location(vscode.Uri.parse(s.location.uri), toRange(s.location.range))
        ));
      }
    })
  );

  startClient();
}

function deactivate() {
  if (client) client.stop();
}

module.exports = { activate, deactivate };
