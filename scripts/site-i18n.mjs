#!/usr/bin/env node
// SPDX-License-Identifier: GPL-3.0-or-later
// The website's translations (site/i18n/<code>.json) against its English (site/index.html's
// data-i18n and data-i18n-attr, and site/app.js's t("key", "English") calls), and the same for the
// questions and answers (site/faq/index.html, site/faq/i18n/<code>.json).
//
//   node scripts/site-i18n.mjs          check: every language has every key, no stale keys, and
//                                        the same tags and {placeholders} as the English
//   node scripts/site-i18n.mjs --write  also rewrite i18n/en.json, the English the translations
//                                        are made from
import { existsSync, readFileSync, writeFileSync } from "node:fs";

const site = new URL("../site/", import.meta.url).pathname;
const js = readFileSync(`${site}app.js`, "utf8");
const tidy = (s) => s.replace(/\s+/g, " ").trim();

const LANGS = [...js.matchAll(/^\s*\["([\w-]+)", "[^"]+"\],$/gm)].map((m) => m[1]);
if (LANGS.length !== 21) throw new Error(`expected 21 languages in app.js, found ${LANGS.length}`);

/** What has to survive translation: tags (with their attributes) and {placeholders}. */
const shape = (s) => [...s.matchAll(/<[^>]+>|\{\w+\}/g)].map((m) => m[0]).sort().join(" ");

let bad = 0;
const fail = (msg) => {
  bad++;
  console.error(msg);
};

/** One page and its folder of translations; `script` holds the t() calls that belong to it. */
function check(page, dir, script) {
  const html = readFileSync(`${site}${page}`, "utf8");
  const en = {};
  const add = (key, value, where) => {
    if (key in en && en[key] !== value) throw new Error(`${key}: two different English texts (${where})`);
    en[key] = value;
  };
  for (const m of html.matchAll(/<(\w+)\b([^>]*?)\sdata-i18n="([^"]+)"([^>]*)>([\s\S]*?)<\/\1>/g)) {
    add(m[3], tidy(m[5]), "html");
  }
  for (const m of html.matchAll(/<\w+\b[^>]*\sdata-i18n-attr="([^"]+)"[^>]*>/g)) {
    for (const pair of m[1].split(";")) {
      const [attr, key] = pair.split(":");
      const v = m[0].match(new RegExp(`\\s${attr}="([^"]*)"`));
      if (!v) throw new Error(`${key}: the tag has no ${attr}`);
      const text = v[1].replace(/&lt;/g, "<").replace(/&gt;/g, ">").replace(/&quot;/g, '"').replace(/&amp;/g, "&");
      add(key, tidy(text), "html");
    }
  }
  for (const m of script.matchAll(/\bt\(\s*"([\w.]+)",\s*"((?:[^"\\]|\\.)*)"/g)) add(m[1], JSON.parse(`"${m[2]}"`), "app.js");

  if (process.argv.includes("--write")) {
    const sorted = Object.fromEntries(Object.keys(en).sort().map((k) => [k, en[k]]));
    writeFileSync(`${site}${dir}en.json`, `${JSON.stringify(sorted, null, 2)}\n`);
  }
  const saved = existsSync(`${site}${dir}en.json`) ? JSON.parse(readFileSync(`${site}${dir}en.json`, "utf8")) : {};
  for (const k of new Set([...Object.keys(en), ...Object.keys(saved)])) {
    if (saved[k] !== en[k]) fail(`${dir}en.json is out of date at ${k} (run with --write)`);
  }
  for (const code of LANGS.filter((c) => c !== "en")) {
    const file = `${site}${dir}${code}.json`;
    if (!existsSync(file)) {
      fail(`${dir}${code}: no ${file}`);
      continue;
    }
    const tr = JSON.parse(readFileSync(file, "utf8"));
    for (const k of Object.keys(en)) {
      if (typeof tr[k] !== "string" || !tr[k].trim()) fail(`${dir}${code}: missing ${k}`);
      else if (shape(tr[k]) !== shape(en[k])) fail(`${dir}${code}: ${k} has other tags or placeholders than the English`);
    }
    for (const k of Object.keys(tr)) if (!(k in en)) fail(`${dir}${code}: ${k} is not used any more`);
  }
  console.log(`${page}: ${Object.keys(en).length} strings, ${LANGS.length} languages`);
}

check("index.html", "i18n/", js);
check("faq/index.html", "faq/i18n/", "");
console.log(bad ? `${bad} problems` : "all there");
process.exit(bad ? 1 : 0);
