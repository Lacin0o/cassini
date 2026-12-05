// Builds OrionAdblock/resources/ubo-resources.json, the scriptlets and
// redirect resources of uBlock Origin in adblock-rust's Resource format
// (what Brave packages for adblock-rust, see brave-core-crx-packager's
// lib/adBlockRustUtils.js). The library embeds the file, so rebuild it and
// the library when moving to a newer uBlock Origin release:
//
//   git clone --depth 1 --branch <tag> https://github.com/gorhill/uBlock
//   node OrionAdblock/tools/generate_resources.mjs <uBlock checkout> <tag>
//
// Scriptlets named trusted-* get permission bit 0: only lists the engine is
// told to trust (uBlock Origin's own and the user's custom filters) may use
// them, as in uBlock Origin.

import fs from 'node:fs';
import path from 'node:path';
import { pathToFileURL } from 'node:url';

const [uboRoot, tag] = process.argv.slice(2);
if (!uboRoot || !tag) {
    console.error('usage: node generate_resources.mjs <uBlock checkout> <tag>');
    process.exit(2);
}
const src = path.resolve(uboRoot, 'src');
const outPath = path.join(path.dirname(new URL(import.meta.url).pathname), '..', 'resources', 'ubo-resources.json');

const TRUSTED = 1;
const resources = [];

// Redirect resources ($redirect=...) and their aliases.
const redirects = (await import(pathToFileURL(path.join(src, 'js', 'redirect-resources.js')))).default;
const mimeByExtension = {
    css: 'text/css', gif: 'image/gif', html: 'text/html', js: 'application/javascript',
    json: 'application/json', mp3: 'audio/mp3', mp4: 'video/mp4', png: 'image/png',
    txt: 'text/plain', xml: 'text/xml',
};
for (const [name, props] of redirects) {
    const file = path.join(src, 'web_accessible_resources', name);
    if (!fs.existsSync(file)) {
        console.warn(`skipped ${name}: no file`);
        continue;
    }
    // `empty` has no extension: an empty response for any request type.
    const mime = name === 'empty' ? 'text/plain' : mimeByExtension[path.extname(name).slice(1)];
    if (!mime) {
        console.warn(`skipped ${name}: unknown type`);
        continue;
    }
    const alias = props.alias === undefined ? [] : [props.alias].flat();
    resources.push({
        name,
        aliases: alias,
        kind: { mime },
        content: fs.readFileSync(file).toString('base64'),
    });
}

// Scriptlets (##+js(...)) and the helper functions they depend on.
const { builtinScriptlets } = await import(pathToFileURL(path.join(src, 'js', 'resources', 'scriptlets.js')));
const names = new Set(builtinScriptlets.map(s => s.name));
for (const s of builtinScriptlets) {
    for (const dep of s.dependencies ?? []) {
        if (!names.has(dep)) console.warn(`${s.name}: missing dependency ${dep}`);
    }
    resources.push({
        name: s.name,
        aliases: s.aliases ?? [],
        kind: { mime: 'application/javascript' },
        content: Buffer.from(s.fn.toString()).toString('base64'),
        dependencies: s.dependencies ?? [],
        permission: s.name.startsWith('trusted-') ? TRUSTED : 0,
    });
}

fs.writeFileSync(outPath, JSON.stringify(resources));
const scriptlets = builtinScriptlets.length;
console.log(`uBlock Origin ${tag}: ${resources.length - scriptlets} redirect resources, ${scriptlets} scriptlets -> ${outPath}`);
fs.writeFileSync(path.join(path.dirname(outPath), 'UBO_VERSION'), `${tag}\n`);
