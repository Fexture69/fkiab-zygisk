import { execSync } from "node:child_process";
import { readdirSync, existsSync, unlinkSync, mkdirSync, readFileSync, writeFileSync } from "node:fs";
import path from "node:path";
import { fileURLToPath } from "node:url";

const __dirname = path.dirname(fileURLToPath(import.meta.url));
const SRC_DIR = path.join(__dirname, "src");
const OUT_DIR = path.join(__dirname, "out");

function cleanOutputDir() {
    mkdirSync(OUT_DIR, { recursive: true });
    if (!existsSync(OUT_DIR)) return;

    const staleFiles = readdirSync(OUT_DIR).filter(f => f.endsWith(".js"));
    staleFiles.forEach(f => {
        unlinkSync(path.join(OUT_DIR, f));
        console.log(`Removed stale: ${f}`);
    });
}

function compile(packageName) {
    const input = path.join(SRC_DIR, `${packageName}.js`);
    const output = path.join(OUT_DIR, `${packageName}.js`);

    if (!existsSync(input)) {
        console.error(`Not found: ${input}`);
        process.exitCode = 1;
        return;
    }

    // the minifier drops comments, so the source's `// key: value` header block
    // (name/url/author/description/version) is copied back on top of the built
    // file: that is what the companion app reads off the device script, and it
    // has to sit in the top comment block for the reader to find it
    const source = readFileSync(input, "utf8");
    const header = source.split("\n")
        .slice(0, 40)
        .filter(line => /^\/\/ [\w-]+: /.test(line))
        .join("\n");

    console.log(`Compiling: ${packageName}`);
    if (packageName == "global") {
        // no -c: keeps __FKIAB_SCRIPTS / debug readability intact
        execSync(`npx frida-compile "${input}" -o "${output}" -S -B iife -T none`, { stdio: "inherit" });
    } else {
        // Compiles il2cpp.js and per-app scripts into minified standalone IIFEs
        execSync(`npx frida-compile "${input}" -o "${output}" -c -S -B iife -T none`, { stdio: "inherit" });
    }

    if (header) {
        writeFileSync(output, header + "\n\n" + readFileSync(output, "utf8"));
    }
    console.log(`Built: out/${packageName}.js`);
}

const args = process.argv.slice(2);

// user_script.js is runtime-only: the user places it raw in the device's
// staging scripts dir (<device_base>/data/scripts/, config\project.conf);
// install.sh copies it, the loader substitutes it as-is. Never compiled here.
const RUNTIME_ONLY = new Set(["user_script"]);

// bridge.js is a library the other scripts import: frida-compile already
// inlines it into each of them, so shipping it as its own out/<name>.js would
// put a dead second copy on the device (and list it as a script in the app).
const LIBRARY_ONLY = new Set(["bridge"]);

if (args.includes("--all") || args.length === 0) {
    cleanOutputDir();

    const files = readdirSync(SRC_DIR).filter(f => f.endsWith(".js"));
    if (files.length === 0) {
        console.warn("No .js files found.");
    }
    files.forEach(f => {
        const name = f.replace(/\.js$/, "");
        if (RUNTIME_ONLY.has(name)) {
            console.log(`Skipping ${f} (runtime-only, not compiled)`);
            return;
        }
        if (LIBRARY_ONLY.has(name)) {
            console.log(`Skipping ${f} (import library, already inside the others)`);
            return;
        }
        compile(name);
    });
} else {
    args.forEach(a => {
        if (RUNTIME_ONLY.has(a)) {
            console.log(`Skipping ${a} (runtime-only, not compiled)`);
            return;
        }
        if (LIBRARY_ONLY.has(a)) {
            console.log(`Skipping ${a} (import library, already inside the others)`);
            return;
        }
        compile(a);
    });
}
