// The only step that has to run before Blood is available.
import { createHash } from "node:crypto"
import { execFileSync } from "node:child_process"
import { createReadStream, createWriteStream } from "node:fs"
import { mkdir, mkdtemp, readFile, rename, rm } from "node:fs/promises"
import { delimiter, dirname, join } from "node:path"
import { pipeline } from "node:stream/promises"
import { setTimeout } from "node:timers/promises"
import { fileURLToPath } from "node:url"

const root = fileURLToPath(new URL("../", import.meta.url))
const version = "0.0.25"
const releases = {
  "win32-x64": ["windows-x86_64.zip", "5a1b0c39c73243f5371d05e60f9f9880255f1d8e3b5069a86c4c77f4bf81b914"],
  "linux-x64": ["linux-x86_64.tar.gz", "0c5e90877eda2a174500dbe02f37b35b0c5e771a7e60919b3eb42cb517fd7e84"],
  "darwin-arm64": ["macos-arm64.tar.gz", "d480f13c805a11a829297fd5dcc9cb0cef71fbcbbacae87725dd3edaabdbe566"],
}

async function digest(path) {
  const hash = createHash("sha256")
  for await (const chunk of createReadStream(path)) hash.update(chunk)
  return hash.digest("hex")
}

async function download(archive, url, expected) {
  try {
    if (await digest(archive) === expected) return
  } catch (error) {
    if (error.code !== "ENOENT") throw error
  }
  const dir = await mkdtemp(join(dirname(archive), "blood-download-"))
  const path = join(dir, "payload")
  try {
    for (let attempt = 0; ; attempt++) {
      try {
        const response = await fetch(url, { signal: AbortSignal.timeout(90_000) })
        if (!response.ok) {
          await response.body?.cancel()
          throw Object.assign(new Error(`HTTP ${response.status} for ${url}`), { status: response.status })
        }
        await pipeline(response.body, createWriteStream(path))
        break
      } catch (error) {
        if (attempt === 2 || (error.status && ![408, 429, 500, 502, 503, 504].includes(error.status))) throw error
        await setTimeout(2000 * (attempt + 1))
      }
    }
    if (await digest(path) !== expected) throw new Error(`Digest mismatch for ${url}`)
    await rename(path, archive)
  } finally {
    await rm(dir, { recursive: true, force: true })
  }
}

const args = process.argv.slice(2)
if (args.length && (args.length !== 1 || args[0] !== "--compiler-only")) {
  throw new Error("Usage: node tools/bootstrap.mjs [--compiler-only]")
}
const host = `${process.platform}-${process.arch}`
if (!releases[host]) throw new Error(`No Blood ${version} compiler for ${host}`)
const workspace = await readFile(join(root, "workspace.blood"), "utf8")
if (!workspace.includes(`toolchain: "${version}"`)) throw new Error("Review the pinned Blood release and digests")
const [suffix, expected] = releases[host]
const name = `blood-${version}-${suffix}`
const archive = join(root, "target", name)
const install = join(root, "target", "blood")
await mkdir(install, { recursive: true })
await download(archive, `https://github.com/anomalyco/blood/releases/download/v${version}/${name}`, expected)
const run = (exe, ...argv) => execFileSync(exe, argv, { cwd: root, stdio: "inherit" })
run("tar", "-xf", archive, "-C", install)
const windows = process.platform === "win32"
const exe = join(install, windows ? "bin/blood.exe" : "blood")
process.env.PATH = dirname(exe) + delimiter + process.env.PATH
process.env.BLOOD_TOOLCHAIN_AUTO = "0"
run(exe, "--version")
if (!args.length) {
  run(exe, "pkg", "fetch")
  run(exe, "--frozen", "build", "tooling.main", "--opt", "2", "-o", windows ? "target/orvia-tools.exe" : "target/orvia-tools")
}
