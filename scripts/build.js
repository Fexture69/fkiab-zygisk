import { execSync } from "node:child_process";
import { readdirSync, existsSync, unlinkSync, mkdirSync } from "node:fs";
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

    console.log(`Compiling: ${packageName}`);
    if (packageName == "global") {
        // no -c: minifier would rename the APP_SCRIPT_GOES_HERE / USER_SCRIPT_GOES_HERE markers
        execSync(`npx frida-compile "${input}" -o "${output}" -S -B iife -T none`, { stdio: "inherit" });
    } else {
        execSync(`npx frida-compile "${input}" -o "${output}" -c -S -B iife -T none`, { stdio: "inherit" });
    }
    console.log(`Built: out/${packageName}.js`);
}

const args = process.argv.slice(2);

// user_script.js is runtime-only: the user places it raw in the device's
// staging scripts dir (<device_base>/data/scripts/, config\project.conf);
// install.sh copies it, the loader substitutes it as-is. Never compiled here.
const RUNTIME_ONLY = new Set(["user_script"]);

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
        compile(name);
    });
} else {
    args.forEach(a => {
        if (RUNTIME_ONLY.has(a)) {
            console.log(`Skipping ${a} (runtime-only, not compiled)`);
            return;
        }
        compile(a);
    });
}
