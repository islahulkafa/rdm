const { cpSync, mkdirSync, writeFileSync } = require("node:fs");
const { join } = require("node:path");
const manifest = require("../extension/manifest.json");

function packageFirefox(output) {
  const source = join(__dirname, "../extension");
  const firefox = {
    ...manifest,
    background: { scripts: ["filters.js", manifest.background.service_worker] }
  };
  delete firefox.key;

  mkdirSync(output, { recursive: true });
  for (const asset of ["background.js", "filters.js", "icons", "popup.css", "popup.html", "popup.js"]) {
    cpSync(join(source, asset), join(output, asset), { recursive: true });
  }
  writeFileSync(join(output, "manifest.json"), JSON.stringify(firefox, null, 2) + "\n");
}

if (require.main === module) {
  const output = join(__dirname, "../build/extension-firefox");
  packageFirefox(output);
  console.log(`Firefox extension: ${join(output, "manifest.json")}`);
}

module.exports = { packageFirefox };
