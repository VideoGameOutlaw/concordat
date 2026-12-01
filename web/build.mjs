// Type-checks and compiles src/ with the TypeScript API, then copies the static files next to it.
import { cpSync, mkdirSync, readFileSync, rmSync } from 'node:fs';
import { dirname, join } from 'node:path';
import { fileURLToPath } from 'node:url';
import ts from 'typescript';

const root = dirname(fileURLToPath(import.meta.url));
rmSync(join(root, 'dist'), { recursive: true, force: true });
mkdirSync(join(root, 'dist'));
const cfg = ts.parseJsonConfigFileContent(JSON.parse(readFileSync(join(root, 'tsconfig.json'), 'utf8')), ts.sys, root);
const program = ts.createProgram(cfg.fileNames, cfg.options);
const diags = [...ts.getPreEmitDiagnostics(program), ...program.emit().diagnostics];
for (const d of diags) {
  const at = d.file ? `${d.file.fileName}:${d.file.getLineAndCharacterOfPosition(d.start).line + 1} ` : '';
  console.error(at + ts.flattenDiagnosticMessageText(d.messageText, '\n'));
}
if (diags.length) process.exit(1);
cpSync(join(root, 'public'), join(root, 'dist'), { recursive: true });
console.log(`${cfg.fileNames.length} modules built`);
