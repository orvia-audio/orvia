// Assemble the public Pages site from explicitly listed assets and committed snapshots.
import {execFileSync} from "node:child_process";
import {createHash} from "node:crypto";
import {copyFileSync, mkdirSync, readFileSync, writeFileSync} from "node:fs";
import {EOL} from "node:os";
import {dirname, join} from "node:path";
import {fileURLToPath} from "node:url";
import {isDeepStrictEqual} from "node:util";

const site = dirname(fileURLToPath(import.meta.url));
const root = dirname(site);
const out = join(root, "dist", "pages");
const media = join(out, "media");
const review = join(out, "review");
const snapshots = "tests/ui/snapshots";

function text(path) {
  return readFileSync(path, "utf8").replace(/\r\n?|\n/g, EOL);
}

function version(content) {
  return createHash("sha256").update(content).digest("hex").slice(0, 16);
}

function page(source, destination, assets) {
  let html = text(join(source, "index.html"));
  for (const [name, content] of Object.entries(assets)) {
    writeFileSync(join(destination, name), content);
    html = html.replaceAll(`"${name}"`, `"${name}?v=${version(content)}"`);
  }
  writeFileSync(join(destination, "index.html"), html);
}

function git(args, input) {
  return execFileSync("git", args, {cwd: root, input, maxBuffer: Infinity, windowsHide: true});
}

function lines(args, input) {
  return git(args, input).toString().split(/\r?\n/).filter(Boolean);
}

// Read both revisions in one Git process. Use byte counts, since PNGs can contain newlines.
function writeImages(blobs) {
  const images = join(review, "images");
  mkdirSync(images, {recursive: true});
  if (!blobs.length) return;
  const data = git(["cat-file", "--batch"], blobs.join("\n") + "\n");
  let offset = 0;
  for (const blob of blobs) {
    const newline = data.indexOf(10, offset);
    const [id, type, size] = data.toString("ascii", offset, newline).split(" ");
    const end = newline + 1 + Number(size);
    if (newline < 0 || id !== blob || type !== "blob" || data[end] !== 10) {
      throw new Error(`Missing or incomplete snapshot ${blob}`);
    }
    writeFileSync(join(images, `${blob}.png`), data.subarray(newline + 1, end));
    offset = end + 1;
  }
}

function buildReview() {
  const commits = lines(["rev-list", "HEAD"]);
  const requests = commits.map(sha => `${sha}:${snapshots}\n`).join("");
  const answers = lines(["cat-file", "--batch-check=%(objectname)"], requests);
  if (answers.length !== commits.length) throw new Error("Incomplete snapshot history");
  const revisions = {};
  const trees = {};
  for (const [i, sha] of commits.entries()) {
    const tree = /^[0-9a-f]{40}$/.test(answers[i]) ? answers[i] : null;
    revisions[sha] = tree;
    if (!tree || trees[tree]) continue;
    const files = {};
    for (const entry of lines(["ls-tree", "-r", tree])) {
      const [metadata, path] = entry.split("\t");
      if (/^(en|ja)\/[a-z0-9-]+\.png$/.test(path)) files[path] = metadata.split(" ")[2];
    }
    trees[tree] = files;
  }

  // Revisions can have different trees but identical sets of reviewable images.
  const history = lines(["log", "--first-parent", "--format=%H %s", "HEAD", "--", `:(glob)${snapshots}/*/*.png`]);
  const recent = history.map(line => [line.slice(0, 40), line.slice(41)]);
  const filesAt = sha => trees[revisions[sha]] ?? {};
  const latest = filesAt(commits[0]);
  const current = recent.find(([sha]) => isDeepStrictEqual(filesAt(sha), latest))?.[0] ?? commits[0];
  const base = recent.find(([sha]) => revisions[sha] && !isDeepStrictEqual(filesAt(sha), latest))?.[0] ?? null;
  const bundled = [...new Set([...Object.values(latest), ...Object.values(filesAt(base))])].sort();
  writeImages(bundled);
  const catalog = {current, base, recent: recent.slice(0, 20), revisions, trees, bundled};
  writeFileSync(join(review, "catalog.json"), JSON.stringify(catalog));

  const source = join(site, "review");
  const pulls = readFileSync(join(source, "pulls.mjs"));
  const name = `pulls.${version(pulls)}.mjs`;
  writeFileSync(join(review, name), pulls);
  page(source, review, {
    "review.css": readFileSync(join(source, "review.css")),
    "review.js": readFileSync(join(source, "review.js"), "utf8").replaceAll("./pulls.mjs", `./${name}`),
  });
}

function copy(source, name) {
  copyFileSync(join(source, name), join(media, name));
}

mkdirSync(media, {recursive: true});
page(site, out, {
  "style.css": readFileSync(join(site, "style.css")),
  "player.js": readFileSync(join(site, "player.js")),
});
for (const name of ["brand-github.svg", "social-card.png"]) copy(site, name);
for (const name of ["orvia.svg", "mixer.png"]) copy(join(root, "assets"), name);
const tabler = join(root, "assets", "tabler");
for (const icon of ["microphone", "chevron-down", "activity", "filter", "volume", "x"]) {
  copy(join(tabler, "outline"), `${icon}.svg`);
}
const samples = join(root, "docs", "samples");
for (const scene of ["air-conditioner", "keyboard"]) {
  for (const method of ["original", "deepfilternet3", "rnnoise", "webrtc"]) copy(samples, `${scene}-${method}.flac`);
}
copy(samples, "compare-16s.mp4");
const notices = [join(root, "LICENSE"), join(tabler, "LICENSE"), join(site, "octicons-LICENSE.txt")];
writeFileSync(join(out, "licenses.txt"), notices.map(text).join(EOL + EOL));
buildReview();
