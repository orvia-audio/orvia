import assert from "node:assert/strict";
import {execFileSync} from "node:child_process";
import {createHash} from "node:crypto";
import {readFileSync} from "node:fs";
import test from "node:test";

const pages = new URL("../dist/pages/", import.meta.url);
const read = path => readFileSync(new URL(path, pages));
const version = path => createHash("sha256").update(read(path)).digest("hex").slice(0, 16);

test("HTML and module imports reference the exact assets that will be served", () => {
  for (const [dir, css, js] of [["", "style.css", "player.js"], ["review/", "review.css", "review.js"]]) {
    const html = read(dir + "index.html").toString();
    for (const name of [css, js]) assert.ok(html.includes(`"${name}?v=${version(dir + name)}"`));
  }
  const script = read("review/review.js").toString();
  const [name, digest] = script.match(/pulls\.([0-9a-f]{16})\.mjs/);
  assert.equal(version("review/" + name), digest);
  assert.ok(!script.includes("./pulls.mjs"));
});

test("the review catalog bundles the current and previous screens with intact Git blob bytes", () => {
  const head = execFileSync("git", ["rev-parse", "HEAD"], {encoding: "utf8"}).trim();
  const {current, base, trees, revisions, bundled} = JSON.parse(read("review/catalog.json"));
  const screens = sha => trees[revisions[sha]] ?? {};
  assert.ok(Object.hasOwn(revisions, head));
  const prefix = "tests/ui/snapshots/";
  const paths = execFileSync("git", ["ls-tree", "-r", "--name-only", "HEAD", "--", prefix], {encoding: "utf8"})
    .split(/\r?\n/).map(path => path.slice(prefix.length)).filter(path => /^(en|ja)\/[a-z0-9-]+\.png$/.test(path));
  assert.deepEqual(Object.keys(screens(head)), paths);
  assert.deepEqual(screens(current), screens(head));
  if (base) assert.notDeepEqual(screens(base), screens(current));
  const expected = new Set([...Object.values(screens(current)), ...Object.values(screens(base))]);
  assert.deepEqual(bundled, [...expected].sort());
  for (const id of bundled) {
    const image = read(`review/images/${id}.png`);
    const actual = createHash("sha1").update(`blob ${image.length}\0`).update(image).digest("hex");
    assert.equal(actual, id);
  }
});
