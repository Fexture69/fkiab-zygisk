package fg

import android.util.Log
import com.fkiab.zygisk.*
import com.fkiab.zygisk._2DevNull
import com.fkiab.zygisk._c
import com.fkiab.zygisk._js
import com.fkiab.zygisk.bundled
import com.fkiab.zygisk.cat
import com.fkiab.zygisk.dataLocalFkiab
import com.fkiab.zygisk.description
import com.fkiab.zygisk.disabledTxt
import com.fkiab.zygisk.doFFContinuePrintfNSNFHeadN10FDone
import com.fkiab.zygisk.forFIn
import com.fkiab.zygisk.fmtSN
import com.fkiab.zygisk.s1dcc92
import com.fkiab.zygisk.scf64b8
import com.fkiab.zygisk.se26549
import com.fkiab.zygisk.url
import com.fkiab.zygisk.mkdirP
import com.fkiab.zygisk.modified_at
import com.fkiab.zygisk.newline
import com.fkiab.zygisk.printf
import com.fkiab.zygisk.rmF
import com.fkiab.zygisk.s01abfc
import com.fkiab.zygisk.s3590cb
import com.fkiab.zygisk.s523048
import com.fkiab.zygisk.s6666cd
import com.fkiab.zygisk.s853aa7
import com.fkiab.zygisk.sbc43aa
import com.fkiab.zygisk.sc30787
import com.fkiab.zygisk.se3e2dc
import com.fkiab.zygisk.scripts
import com.fkiab.zygisk.space
import com.fkiab.zygisk.statCNSY
import com.fkiab.zygisk.su
import com.fkiab.zygisk.targetPackagesTxt
import com.fkiab.zygisk.user
import kotlin.jvm.Synchronized

/**
 * The module's own files on the device: its state tree, the allowlist the Scope page edits and
 * the two script directories the Scripts page lists. All of it belongs to root, so every read
 * and write is one shell command run through su.
 *
 * ROOT IS ASKED ONCE FOR THE WHOLE APP RUN: MainActivity's coroutine calls startSu(), which opens
 * a single su shell and keeps it for the life of the activity. Every command below is written
 * into that shell and its output is read back up to a per-command end marker, so the root manager
 * is offered access one time and nothing here can ask again. A shell the manager refused is not
 * reopened either: the pages say what could not be done, and the next app run asks once again.
 * Only a shell Android reaped behind the app (the su dies when the app has been cached long
 * enough) is opened fresh and the failed command is given one retry through it.
 * (The log page's logcat stream never ends, so it has no end marker to come back to: it runs
 * detached inside this same shell, writing to a device file the page reads back piece by piece,
 * rather than opening a second su the manager would be asked about a second time.)
 *
 * Listings treat a missing file as nothing, so only the writes have a reason to complain.
 */

/** One shell command and what it answered: the command's output and its exit code. */
data class SuRun(val text: String, val code: Int)

/** One script file the module has: which side of the composition it sits on, its name, the moment its contents were last written, their size and the day the file on the device was last written. */
data class ScriptFile(val kind: String, val name: String, val modified: Long, val size: Long, val modifiedAt: String, val description: String?, val url: String?)

/** The first lines of one script, under the path they were read from, which is where its header block sits. */
data class ScriptHead(val path: String, val lines: List<String>)

/**
 * The app's root shell for the whole app run: one su process, opened once, that every command
 * below is written into. Commands come back through an end marker of their own, so one
 * command's output and exit code never hide behind the next one's.
 */
private class SuShell {

    // the shell is asked for once, with no command of its own, so it reads its
    // commands from its stdin and the root manager is offered access one time.
    private val process = Runtime.getRuntime().exec(arrayOf(su()))
    private val source = process.inputStream.bufferedReader()

    // one marker per command, counted up, paired with a per-shell random nonce so
    // command output (e.g. a user script containing `@1@ 0`) can never terminate a read early
    private val sessionNonce = java.util.UUID.randomUUID().toString().replace("-", "")
    private val pidPrefix = "__PID_${sessionNonce}:"
    private var marker = 0

    // the id a background command echoed most recently, so it can be killed later
    private var lastPid = 0

    // every command is written in and read back whole before the next: one shell, one stream,
    // so two commands at once (a page and the log stream) would tangle each other's output
    private val lock = Any()

    // a shell whose write or read has failed is gone for good: the su process behind it died
    // (Android reaps it when the app was cached), and nothing more can ever go through it
    var isDead = false
        private set

    /**
     * Puts one whole command into the shell's stdin: a command is one short line, so one write
     * takes it. The write has to be flushed too, because the stream the JVM hands out buffers
     * what it is given and the shell sits waiting for a command until it is actually delivered.
     */
    private fun send(command: String): Boolean {
        return try {
            val sink = process.outputStream
            sink.write((command + newline()).toByteArray())
            sink.flush()
            true
        } catch (e: Exception) {
            // the shell has gone: there is nothing left to write into
            isDead = true
            Log.w("FKIAB-APP", "send failed: $e")
            false
        }
    }

    /** Ends the shell process, so its streams and its su are let go of, dead shell or not. */
    fun close() {
        try {
            process.destroy()
        } catch (e: Exception) {
            // a shell already gone was not worth complaining about
        }
    }

    /**
     * Runs one command: it is written in, and its output is read back up to the end marker.
     * The marker is hung off with `;` and not `&&`: a command that ends non-zero (a `cat` of
     * a script that is not written yet, say) still answers with its code, while a command
     * behind `&&` that failed would leave the reader waiting forever for a marker that was
     * never echoed, and every command after it waiting forever behind it.
     */
    fun run(command: String): SuRun? = synchronized(lock) {
        marker++
        val token = at() + sessionNonce + "_" + marker + at()

        if (!send(command + sbc43aa() + echo() + space() + token + space() + dollarQuestion())) {
            return SuRun("", -1)
        }

        val text = StringBuilder()
        var code = -1

        while (true) {
            val line = source.readLine()
            if (line == null) {
                // the su process behind the shell died mid-answer: its end of the pipe closed
                isDead = true
                Log.w("FKIAB-APP", "shell EOF: the su process is gone")
                break
            }

            // the marker answers with its exit code: `@<nonce>_3@ 0`
            val ended = parseEndMarker(line, token)
            if (ended != null) {
                code = ended
                break
            }

            text.append(line + newline())
        }

        SuRun(text.toString(), code)
    }

    /**
     * Runs one command detached in the shell: it is launched in the background writing to the
     * given file, and only its own tagged id answers the marker, so a stream that never ends
     * (logcat) can live inside the one shell instead of opening a second su the root manager
     * would be asked about all over again. Only this tagged id updates `lastPid` — arbitrary
     * numeric lines from generic `run()` calls are never treated as PIDs.
     */
    fun runBackground(command: String, to: String): SuRun? = synchronized(lock) {
        val result = run(command + sc30787() + shellQuote(to) + redirect21() + ampEcho() + pidPrefix + bang())
        if (result != null) {
            val pid = parseBackgroundPid(result.text, pidPrefix)
            if (pid != null && pid > 0) {
                lastPid = pid
            }
        }
        result
    }

    /** Takes away the last command runBackground launched, when there was one. */
    fun stop(): Boolean = synchronized(lock) {
        val pid = lastPid
        lastPid = 0
        // a kill of its own, written into the shell: `2>/dev/null` keeps an id already gone
        // quiet and `|| :` ends the line well, so the marker answers the kill as done well
        // whether that process is still there or not
        pid > 0 && run(kill() + pid + nullErr() + orColon()) != null
    }
}

private var suShell: SuShell? = null
private var rootAsked = false
private var rootStatus = checkingRoot()

/**
 * Opens the app's one root shell and says what root access it got. MainActivity's coroutine
 * calls this once, before any page asks for anything, so the root manager sees exactly one
 * request per app run and every command below goes through the shell it opens. The same
 * answer comes back for as long as the shell lives, which is as long as the app does.
 * Synchronized so a page that reads while MainActivity is still opening the shell (a task
 * restored straight into the editor, say) waits for the answer instead of meeting a shell
 * that is not open yet.
 */
@Synchronized
fun startSu(): String {
    if (rootAsked) return rootStatus

    rootAsked = true

    val shell = try {
        SuShell()
    } catch (e: Exception) {
        // there is no su program to talk to
        null
    }

    rootStatus = if (shell == null) {
        noSuOnThisDevice()
    } else {
        // the shell only counts as root when it answers, and answers as uid 0
        val probe = shell.run(id())
        if (probe != null && probe.code == 0) {
            suShell = shell
            rootAccessAllowed()
        } else {
            // The probe failed: this shell (and the su process behind it) is
            // useless, so let it go instead of dropping it on the floor.
            shell.close()
            rootAccessDenied()
        }
    }

    return rootStatus
}

/** What the one root grant this app run has, which is what the title's subtitle says. */
fun rootAccessStatus(): String = rootStatus

/**
 * Runs one shell command through the app's root shell, or null when there is no shell to run
 * it through. A shell Android reaped behind the app (it was cached while another app ran, and
 * its su died with it) is opened fresh and the command is given one retry through the new
 * shell: every command here is idempotent, so a second pass is as good as a first one.
 */
fun run(command: String): SuRun? {
    val shell = readyShell() ?: return null
    val first = shell.run(command)
    if (!shell.isDead) return first
    return reopenSu()?.run(command)
}

/** Opens the app's root shell if needed and hands it out, or null when it cannot be had. */
private fun readyShell(): SuShell? {
    if (suShell == null) {
        // a page asked before MainActivity's coroutine did; opening the shell here
        // still leaves the root manager with one request, because startSu keeps
        // whatever it got for the rest of the app run.
        startSu()
    }

    return suShell
}

/** Takes away a dead shell and opens its successor, answering with it or with nothing. */
@Synchronized
private fun reopenSu(): SuShell? {
    Log.w("FKIAB-APP", "the root shell died: opening a new one")
    suShell?.close()
    suShell = null
    rootAsked = false
    startSu()
    return suShell
}

/** Runs one command detached in the app's root shell, its output going to a device file. */
fun runBackground(command: String, to: String): SuRun? {
    val shell = readyShell() ?: return null
    val first = shell.runBackground(command, to)
    if (!shell.isDead) return first
    return reopenSu()?.runBackground(command, to)
}

/** Takes away the command the last runBackground launched, when a shell is open to do it. */
fun stopBackground() {
    suShell?.stop()
}

/** The file the log page's stream is written to while it runs detached in the one shell. */
fun appLogFile(): String = stateDir() + s6666cd() + data() + s6666cd() + appLog()

/** The module's state tree. */
fun stateDir(): String = dataLocalFkiab()

/** The module's allowlist: one app per line. */
fun allowlistFile(): String = stateDir() + s6666cd() + targetPackagesTxt()

/** One side of the module's scripts: its bundled or its user directory. */
fun kindDir(kind: String): String = stateDir() + s6666cd() + scripts() + s6666cd() + kind

/** The names switched off on one side. */
fun disabledFile(kind: String): String = kindDir(kind) + s6666cd() + disabledTxt()

/**
 * The script file of one package on one side.
 *
 * The name is a bare file name and nothing else: it is joined onto the script directory and the
 * whole path is then handed to a root shell, so a `../` in it would walk out of the tree and let a
 * write or a delete land on any file root owns. A name that is not bare is refused here, before a
 * path exists, rather than being turned into a path somebody else's command is trusted with.
 *
 * This throws `IllegalArgumentException` on an invalid name. Every caller takes its name either
 * from a package picker or from a row of [scriptFiles], which drops a file whose name would not
 * pass [isValidScriptName], so no path built here can throw on a name the device handed us.
 */
fun scriptFile(kind: String, name: String): String {
    require(isValidScriptName(name)) { "invalid script name: $name" }
    return kindDir(kind) + s6666cd() + name + _js()
}

/** The longest script name the app will address: every real one is a package name or a word. */
internal const val MAX_SCRIPT_NAME = 200

/**
 * Whether a script name is safe to join onto a script directory: a bare file name, with no path in
 * it, no traversal, no leading dot, nothing blank and nothing longer than [MAX_SCRIPT_NAME].
 *
 * Package names (`com.example.app`), the module's own names (`global`, `user_script`) and the words
 * people give their own scripts all pass, including spaces and dashes. Anything carrying a
 * separator, a control character, `..` or a leading dot does not, so neither
 * `../../modules/fkiab/module.prop` nor `.hidden` can name a file outside the script tree. `..` is
 * refused anywhere in the name rather than only as a path segment: no real script needs two dots in
 * a row, and the stricter rule is the shorter one to get right.
 */
internal fun isValidScriptName(name: String): Boolean {
    if (name.isEmpty() || name.isBlank()) return false
    if (name.length > MAX_SCRIPT_NAME) return false
    if (name.startsWith(".")) return false
    if (name.contains("..")) return false
    if (name.contains('/') || name.contains('\\')) return false
    // control characters are never part of a real script name, and a line break in one would tear
    // the name out of the line-based name files (`disabled.txt`) and out of the listing above
    if (name.any { it.isISOControl() }) return false
    return true
}

/**
 * Whether a whole path is one the app may hand a root shell to write or delete: a file of the
 * module's own state tree, with no `..` segment and no NUL in it.
 *
 * This is the second line behind [isValidScriptName]. The write and delete helpers take a path, not
 * a name, so they cannot lean on the name rule alone; and they are the last stop before
 * `printf > path` and `rm -f path` run as root, which is exactly where a path that walked out of
 * the tree has to be turned away.
 *
 * The tree is the boundary rather than just its `scripts` directory: the allowlist
 * (`target_packages.txt`) sits beside `scripts` and is rewritten through the same [writeFile], and a
 * check that only allowed `scripts/…` would have refused every scope save. Nothing outside
 * `/data/local/fkiab/` is ever written or removed by this app.
 */
internal fun isWritableModulePath(path: String): Boolean {
    val tree = stateDir() + s6666cd()
    // the tree itself is something to sit under, never a file to overwrite or remove
    if (path.length <= tree.length) return false
    if (!path.startsWith(tree)) return false
    if (path.contains('\u0000')) return false
    return !path.split(s6666cd()).contains("..")
}

/** [isWritableModulePath] as an assertion, for a caller that would rather fail loudly than skip. */
internal fun assertInsideScripts(path: String) {
    require(isWritableModulePath(path)) { "refusing a path outside the module tree: $path" }
}

/** The names in a name file: comments and blank lines say nothing, so they are skipped. */
fun lineNames(text: String): List<String> = text.split(newline())
    .map { it.trim() }
    .filter { it.isNotBlank() && !it.startsWith(s01abfc()) }

/** The names a file holds, or nothing at all when there was no su to read it with. */
fun names(path: String): List<String>? {
    val read = readFile(path)
    if (read == null) return null
    return lineNames(read.text)
}

/** Single-quotes an argument for POSIX sh, escaping embedded single quotes as `'\''`. */
internal fun shellQuote(arg: String): String =
    s3590cb() + arg.replace(s3590cb(), s853aa7()) + s3590cb()

/** Parses a command end-marker line (`<token> <exitCode>`), or null if this is normal output. */
internal fun parseEndMarker(line: String, token: String): Int? {
    if (!line.startsWith(token)) return null
    val tail = line.removePrefix(token)
    if (!tail.startsWith(space())) return null
    return tail.removePrefix(space()).toIntOrNull()
}

/** Extracts the tagged background PID from `runBackground` output, ignoring all other lines. */
internal fun parseBackgroundPid(output: String, pidPrefix: String): Int? {
    return output.split(newline()).asReversed().firstNotNullOfOrNull { line ->
        if (!line.startsWith(pidPrefix)) null
        else line.removePrefix(pidPrefix).trim().toIntOrNull()?.takeIf { it > 0 }
    }
}

/**
 * Reads a file of the module's own tree as root. The path is quoted, so there is no injection
 * here, but an unguarded `cat` would still hand back any file on the device — the same tree rule
 * the write and delete helpers use applies to reads. Callers name files inside the tree, so a
 * path that walked out of it is a bug, and answering null (the "could not read" shape the callers
 * already handle) is the safe answer rather than refusing the whole read path at runtime.
 */
fun readFile(path: String): SuRun? {
    if (!isWritableModulePath(path)) {
        Log.w("FKIAB-APP", "refusing to read outside the module tree: $path")
        return null
    }
    return run(cat() + shellQuote(path) + _2DevNull())
}

/**
 * Every script file on the device, from one `stat` over both script directories: it answers with
 * the path, the size and the modification time of each file in the globs, the time twice over —
 * the epoch seconds and the day they stand for. The shell turns the file's modification time
 * into a date in the device's own timezone, which is what the sheet shows; the epoch is what the
 * listing sorts by. A directory that is not there lists nothing, so an uninstalled module simply
 * has no rows. Nothing at all when there was no su to list with, which is how the callers
 * report a root problem.
 */
fun scriptFiles(): List<ScriptFile>? {
    val listing = run(
        statCNSY() + kindDir(bundled()) + s523048() + space() + kindDir(user()) + s523048() + _2DevNull() +
            whileIfsReadRPSTDoPrintfSSSSNPSDateTDTYMDDone()
    ) ?: return null

    val heads = scriptHeads() ?: return null

    return listing.text.split(newline()).mapNotNull { line ->
        // <path>|<size>|<epoch>|<date>
        val found = line.trim().split("|")
        if (found.size < 4) return@mapNotNull null

        val path = found[0]
        val kind = when {
            path.startsWith(kindDir(bundled()) + s6666cd()) -> bundled()
            path.startsWith(kindDir(user()) + s6666cd()) -> user()
            else -> return@mapNotNull null
        }

        // only a .js file is a script: the name files sit in the same directory
        val file = path.substringAfterLast(s6666cd())
        if (!file.endsWith(_js())) return@mapNotNull null

        // a file on the device can be called anything, and its name is what every row action later
        // turns back into a path. One whose name is not a bare name names nothing this app may
        // address, so it is not listed at all: no row means no tap, no save and no delete for it.
        val name = file.removeSuffix(_js())
        if (!isValidScriptName(name)) {
            Log.w("FKIAB-APP", "skipping a script whose name is not a bare name: $path")
            return@mapNotNull null
        }

        // the header block of the file itself, from the same load
        val headsOf = headLines(heads, path)

        ScriptFile(
            kind = kind,
            name = name,
            // the moment its contents were last written: a user script by its own file time,
            // a bundled one by what its `// modified-at:` says, since the mtime of a file the
            // module installed only remembers the install
            modified = if (kind == user()) (found[2].toLongOrNull() ?: 0L) * 1000L
            else modifiedOf(headerOf(headsOf, modified_at())),
            size = found[1].toLongOrNull() ?: 0L,
            // the day the shell answered with, already the device's own timezone
            modifiedAt = found[3],
            description = headerOf(headsOf, description()),
            url = headerOf(headsOf, url()),
        )
    }
}

/**
 * The first lines of every script, from one shell loop over both script directories: it says
 * `@@@ <path>` before each file's first ten lines, which is where the `// key: value` header block
 * sits. A glob that matches nothing leaves no block behind, so an uninstalled module simply has
 * no heads.
 */
/** Nothing at all when there was no su to read with. */
fun scriptHeads(): List<ScriptHead>? {
    val read = run(
        forFIn() + kindDir(bundled()) + s523048() + _js() + space() + kindDir(user()) + s523048() + _js() +
            doFFContinuePrintfNSNFHeadN10FDone()
    ) ?: return null

    return read.text.split(s1dcc92()).mapNotNull { block ->
        val lines = block.split(newline())
        if (lines.isEmpty() || lines[0].isEmpty()) return@mapNotNull null

        ScriptHead(path = lines[0], lines = lines.drop(1))
    }
}

/** The first lines of the script sitting at this path, nothing when its head was not read. */
private fun headLines(heads: List<ScriptHead>, path: String): List<String> =
    heads.mapNotNull { it -> if (it.path == path) it.lines else null }.firstOrNull().orEmpty()

/**
 * One header tag of a script: the `// key: value` block sits in the first lines and its order is
 * free, so a tag that is missing or says nothing has no value to show.
 */
private fun headerOf(lines: List<String>, key: String): String? {
    val prefix = scf64b8() + key + se26549()

    return lines.mapNotNull { line ->
        if (!line.startsWith(prefix)) return@mapNotNull null

        val value = line.removePrefix(prefix).trim()
        if (value.isEmpty()) return@mapNotNull null

        value
    }.firstOrNull()
}

/**
 * Epoch millis of a `// modified-at:` value read as UTC, so the device timezone never takes
 * part: `d/M/yyyy H:mm`, `yyyy-MM-dd HH:mm`, `yyyy-MM-ddTHH:mm:ssZ` and their seconds forms.
 * Zero when the tag is missing or unreadable, which sorts the script to the bottom.
 */
fun modifiedOf(tag: String?): Long {
    val raw = tag?.trim()?.takeIf { it.isNotEmpty() } ?: return 0L

    // the day and the clock of the stamp, whichever shape the tag was written in
    val marks = raw.replace('T', ' ').removeSuffix("Z").trim().split(" ")
    if (marks.size != 2) return 0L

    val day: Int
    val month: Int
    val year: Int
    if (marks[0].contains('/')) {
        val date = marks[0].split("/")
        if (date.size != 3) return 0L
        day = date[0].toIntOrNull() ?: return 0L
        month = date[1].toIntOrNull() ?: return 0L
        year = date[2].toIntOrNull() ?: return 0L
    } else {
        val date = marks[0].split("-")
        if (date.size != 3) return 0L
        year = date[0].toIntOrNull() ?: return 0L
        month = date[1].toIntOrNull() ?: return 0L
        day = date[2].toIntOrNull() ?: return 0L
    }

    val clock = marks[1].split(":")
    if (clock.size < 2 || clock.size > 3) return 0L
    val hour = clock[0].toIntOrNull() ?: return 0L
    val minute = clock[1].toIntOrNull() ?: return 0L
    val second = if (clock.size == 3) clock[2].toIntOrNull() ?: return 0L else 0

    if (year < 1970 || month !in 1..12 || day !in 1..31 || hour > 23 || minute > 59 || second > 59) return 0L

    return (daysSinceEpoch(year, month, day) * 86400L + hour * 3600L + minute * 60L + second) * 1000L
}

/** The days between 1970-01-01 and a calendar day in the proleptic Gregorian calendar. */
private fun daysSinceEpoch(year: Int, month: Int, day: Int): Long {
    var y = year.toLong()
    if (month <= 2) y -= 1

    val era = (if (y >= 0) y else y - 399) / 400
    val yearOfEra = y - era * 400
    val dayOfYear = (153 * (month + (if (month > 2) -3 else 9)) + 2) / 5 + day - 1
    val dayOfEra = yearOfEra * 365 + yearOfEra / 4 - yearOfEra / 100 + dayOfYear

    return era * 146097 + dayOfEra - 719468
}

/**
 * Writes a whole file, making its directory first. Each line is single-quoted so the shell takes
 * it as text, `'\''` being how a quote inside the text has to be written. printf repeats its one
 * format over every argument, so the format is said once and the lines follow it.
 *
 * A path outside the module's own state tree is refused before the shell sees it. These write as
 * root, so a path that walked out of the tree through a `..` is the one thing that must not reach
 * `printf > path`: the write is skipped, the command is never formed, and the caller is told the
 * same way it is told a missing `su` — the path is not one this app writes.
 */
fun writeFile(path: String, lines: List<String>): SuRun? {
    if (!isWritableModulePath(path)) {
        Log.w("FKIAB-APP", "refusing to write outside the module tree: $path")
        return null
    }

    var command = mkdirP() + shellQuote(path.substringBeforeLast(s6666cd())) + se3e2dc() + printf()

    if (lines.isNotEmpty()) {
        command += fmtSN()
    } else {
        // no lines at all: printf wants a format of its own and, given none, exits non-zero
        // even though the redirect already emptied the file. An empty quoted format prints
        // nothing and ends fine, so emptying a file is not mistaken for a failed write.
        command += s3590cb() + s3590cb() + space()
    }

    lines.forEach { line ->
        command += shellQuote(line) + space()
    }

    return run(command + sc30787() + shellQuote(path))
}

/** Replaces one of the name files, the allowlist and the two disabled files share this shape. */
fun writeNames(path: String, names: List<String>): SuRun? = writeFile(path, names)

/**
 * Writes a script's text as it stands: the file holds the text with at most one newline at its
 * end, so saving the same text twice writes the same file twice over. A text field hands out one
 * final newline and `writeFile` ends every line with one, so a naive split of the text would turn
 * that final newline into a blank line at the end of the file and grow it a line every save.
 */
fun writeText(path: String, text: String): SuRun? =
    writeFile(path, if (text.isEmpty()) emptyList() else text.removeSuffix(newline()).split(newline()))

/** Takes a script file away. A path outside the module tree is refused, as it is for a write. */
fun removeFile(path: String): SuRun? {
    if (!isWritableModulePath(path)) {
        Log.w("FKIAB-APP", "refusing to remove outside the module tree: $path")
        return null
    }
    return run(rmF() + shellQuote(path) + space() + _2DevNull())
}

/** Whether a su run is worth reporting: nothing to report when it started and ended fine. */
fun failure(run: SuRun?, missingSu: String, denied: String): String? {
    if (run == null) return missingSu
    if (run.code != 0) return denied
    return null
}

/** A file's size the way a person reads it. */
fun sizeLabel(bytes: Int): String {
    if (bytes < 1000) return "$bytes B"
    if (bytes < 1_000_000) return "${bytes / 1000} KB"
    return "${bytes / 1_000_000} MB"
}
