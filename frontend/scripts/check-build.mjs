import { readdir, readFile, stat } from 'node:fs/promises';
import { resolve } from 'node:path';
import { fileURLToPath } from 'node:url';

const EXPECTED_FILES = ['app.js', 'index.html', 'style.css'];
const MAX_FILE_SIZE = 1_048_576;

function attributeValue(tag, name) {
  const match = tag.match(new RegExp(`(?:^|\\s)${name}\\s*=\\s*(["'])(.*?)\\1`, 'i'));
  return match?.[2];
}

export async function checkBuild(outDir) {
  const files = (await readdir(outDir)).sort();
  if (files.length !== EXPECTED_FILES.length || files.some((file, index) => file !== EXPECTED_FILES[index])) {
    throw new Error('Build output must contain exactly index.html, app.js, style.css');
  }

  for (const file of files) {
    const fileStat = await stat(resolve(outDir, file));
    if (fileStat.size > MAX_FILE_SIZE) {
      throw new Error(`${file} exceeds the 1 MiB firmware upload limit`);
    }
  }

  const html = await readFile(resolve(outDir, 'index.html'), 'utf8');
  if (html.includes('/app.js?') || html.includes('/style.css?')) {
    throw new Error('Asset URLs must not contain a query string');
  }

  const hasAppScript = (html.match(/<script\b[^>]*>/gi) ?? [])
    .some((tag) => attributeValue(tag, 'src') === '/app.js');
  const hasStylesheet = (html.match(/<link\b[^>]*>/gi) ?? []).some((tag) => {
    const rel = attributeValue(tag, 'rel');
    return rel?.split(/\s+/).some((value) => value.toLowerCase() === 'stylesheet')
      && attributeValue(tag, 'href') === '/style.css';
  });
  if (!hasAppScript || !hasStylesheet) {
    throw new Error('index.html must reference exact bare asset URLs /app.js and /style.css');
  }
}

if (process.argv[1] && resolve(process.argv[1]) === fileURLToPath(import.meta.url)) {
  await checkBuild(process.argv[2]);
}
