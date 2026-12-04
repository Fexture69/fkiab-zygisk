package fg

import android.app.Application
import android.content.Context
import android.content.Intent
import androidx.lifecycle.AndroidViewModel
import androidx.lifecycle.viewModelScope
import com.fkiab.zygisk.*
import com.fkiab.zygisk.CouldNotReadTheLog1S
import com.fkiab.zygisk.EditingTheModuleScopeOrScriptsNeedsRootTheAppRunsSuAndNoSuWaf6ea16
import com.fkiab.zygisk.RootAccessWasDeniedAllowRootForFkiabInYourRootManagerThenRetd6a4d0
import com.fkiab.zygisk.comFkiabZygisk
import com.fkiab.zygisk.echo
import com.fkiab.zygisk.bundled
import com.fkiab.zygisk.user
import com.fkiab.zygisk.newline
import com.fkiab.zygisk.mkdirP
import com.fkiab.zygisk.pkillFLogcatVTagSFkiabZygiskVFkiabJsVLogcatBAllCLogcatVTagSFec793a
import com.fkiab.zygisk.amForceStop
import com.fkiab.zygisk.s6666cd
import com.fkiab.zygisk.sbc43aa
import com.fkiab.zygisk.space
import com.fkiab.zygisk.tailC
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.channels.Channel
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.receiveAsFlow
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.sync.Mutex
import kotlinx.coroutines.sync.withLock
import kotlinx.coroutines.isActive
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext

data class UiState(
    val scope: List<ScopeRow> = emptyList(),
    val scripts: List<ScriptRow> = emptyList(),
    // the device has no su: nothing about the module could be read
    val rootNeeded: Boolean = false,
)

class MainViewModel(application: Application) : AndroidViewModel(application) {

    private val logsArray = ArrayDeque<String>()

    private val _logText = MutableStateFlow("")

    /**
     * The whole log as one text: the page renders it as it stands, so entering the page never
     * replays anything — the buffer is the screen and the screen is the buffer.
     */
    val logText = _logText.asStateFlow()

    /** Adds the lines to the buffer and lets the page catch up with the whole of it. */
    fun addLogs(lines: List<String>) {
        val text = synchronized(logsArray) {
            logsArray.addAll(lines)

            while (logsArray.size > LOG_LINES) {
                logsArray.removeFirst()
            }

            logsArray.joinToString(newline())
        }

        _logText.value = text
    }

    fun addLog(line: String) = addLogs(listOf(line))

    fun getLogs(): String {
        return synchronized(logsArray) {
            logsArray.joinToString(newline())
        }
    }

    fun clearLogs() {
        synchronized(logsArray) {
            logsArray.clear()
        }
        _logText.value = ""
    }

    var autoScroll = true

    /** Something a page could not do because of root: no su, or a request the manager denied. */
    private val _rootProblem = Channel<String>(Channel.BUFFERED)

    val rootProblem = _rootProblem.receiveAsFlow()

    private var logcatJob: Job? = null

    /**
     * Streams the module's log for the life of the app, without ever asking the root manager
     * twice: logcat runs detached inside the app's one root shell, its output going to a device
     * file, and each poll reads only what came after the last read's end. The stream belongs to
     * the app and not to the log page — entering or leaving that page never stops it — so the
     * page shows the whole log it holds the moment it is opened, and no line written while the
     * page was away is missed. The stream's first act is one command that kills, clears and
     * starts: the pkill of its own command line, because an earlier app run whose shell Android
     * reaped leaves its detached logcat running behind this one and two streams appending to one
     * file would hand every line out twice over; then a `logcat -b all -c`, so the fresh stream
     * reads only the log of its own moment and no old buffer is ever handed to the page as if it
     * were new; and only then the logcat itself.
     */
    fun startLogcatStreaming() {
        if (logcatJob != null) {
            return
        }

        logcatJob = viewModelScope.launch(Dispatchers.IO) {
            val file = appLogFile()

            // the stream writes into the data directory: the module's install does not make it
            // and a shell redirect never makes a missing directory of its own, so the logcat
            // behind a detached run would only fail quietly into the one shell it died in
            run(mkdirP() + file.substringBeforeLast(s6666cd()))

            // the stream lives in the shared shell, so a missing answer means there was no su
            if (runBackground(pkillFLogcatVTagSFkiabZygiskVFkiabJsVLogcatBAllCLogcatVTagSFec793a(), file) == null) {
                addLog(ReadingTheModuleLogNeedsRootTheAppRunsSuLogcatAndNoSuWasFoun944dea())
                return@launch
            }

            try {
                // the file only grows at its end while logcat runs, so each poll asks for the
                // bytes past the last read's end and nothing is ever handed out twice; a line
                // the stream has not finished writing waits in pending until it has
                var read = 0L
                var pending = ""

                while (isActive) {
                    delay(500)

                    // `; echo` puts a line break of its own between what the tail printed and
                    // the shell's end marker: a file whose last line has no newline of its own
                    // would otherwise glue its end onto the marker, and the answer would never
                    // come to an end — and the blank line that echo adds is the one newline the
                    // length below takes back off, so the read stays byte for byte true
                    val fresh = run(tailC() + (read + 1) + space() + file + sbc43aa() + echo())
                        ?: continue

                    if (fresh.text.isEmpty()) continue

                    read += fresh.text.length - 1

                    val lines = (pending + fresh.text).split(newline())
                    pending = lines.last()
                    val whole = lines.dropLast(1).filter { it.isNotEmpty() }

                    if (whole.isNotEmpty()) {
                        addLogs(whole)
                    }
                }
            } catch (e: CancellationException) {
                // the stream was asked to end: a cancelled wait is not a reading failure, and
                // its exception has no place in the log the next start reads as a fresh page
            } catch (e: Exception) {
                addLog(String.format(CouldNotReadTheLog1S(), e.message ?: e.javaClass.simpleName))
            }
        }
    }

    /** Ends the stream and takes its detached logcat away, so the shell is left alone. */
    fun stopLogcatStreaming() {
        logcatJob?.cancel()
        logcatJob = null
        // the detached logcat is taken away here rather than in the cancelled job's tail: a
        // restart's own launch would otherwise race the old kill over the order in the shell
        stopBackground()
    }

    /** Ends the stream and starts it over: the file and the page are emptied along with it,
     * so what the screen shows after the press is the log from that moment on. */
    fun retryLogcatStreaming() {
        stopLogcatStreaming()
        clearLogs()
        startLogcatStreaming()
    }

    /** Force-stops one app of the Scope page through the root shell, the way the launcher's
     * own app-info page does it: the app dies completely and its next start begins afresh. */
    fun forceStopApp(item: ScopeRow) {
        viewModelScope.launch(Dispatchers.IO) {
            run(amForceStop() + item.packageName)
        }
    }

    /** Brings one app of the Scope page up the way its launcher icon would. An app the
     * launcher has no screen for answers the tap with nothing. */
    fun launchApp(item: ScopeRow) {
        val intent = getApplication<Application>().packageManager
            .getLaunchIntentForPackage(item.packageName) ?: return
        try {
            getApplication<Application>().startActivity(intent.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK))
        } catch (e: Exception) {
            // the app answers to no intent right now: killed and gone from the recents, say
        }
    }

    private val _state = MutableStateFlow(UiState())
    val state = _state.asStateFlow()

    /** Reads the module's files: the apps the Scope page offers and the scripts it has. */
    fun refresh() {
        viewModelScope.launch {
            val loaded = withContext(Dispatchers.IO) { load(getApplication<Application>()) }

            _state.update {
                it.copy(
                    scope = loaded.scope,
                    scripts = loaded.scripts,
                    rootNeeded = loaded.rootNeeded
                )
            }
        }
    }

    private class Loaded(
        val scope: List<ScopeRow>,
        val scripts: List<ScriptRow>,
        val rootNeeded: Boolean
    )

    private fun load(context: Context): Loaded {
        val rawAllowlist = names(allowlistFile())
        val allowlisted = rawAllowlist.orEmpty()
        val scoped = allowlisted.toSet()

        val launchers = launcherApps(context)
        val packages = launchers + allowlisted

        val scope = packages.map { packageName ->
            ScopeRow(
                packageName = packageName,
                label = scopeLabel(context, packageName),
                inScope = scoped.contains(packageName),
            )
        }.filter { it.packageName != comFkiabZygisk() }
            .distinctBy { it.packageName }.sortedBy { it.label.lowercase() }

        val rawBundledOff = names(disabledFile(bundled()))
        val rawUserOff = names(disabledFile(user()))
        val rawScripts = scriptFiles()

        val offBundled = rawBundledOff.orEmpty().toSet()
        val offUser = rawUserOff.orEmpty().toSet()

        val scripts = rawScripts.orEmpty().map { file ->
            ScriptRow(
                kind = file.kind,
                packageName = file.name,
                enabled = !if (file.kind == user()) offUser.contains(file.name) else offBundled.contains(file.name),
                size = file.size,
                modified = file.modified,
                modifiedAt = file.modifiedAt,
                description = file.description,
                url = file.url,
            )
        }.sortedWith(
            // the newest script runs first, the way the module itself orders them: a tie broken
            // by name, a script that names no time sorted to the bottom, and `global.js`, which
            // the runtime needs first, pinned below everything
            compareBy<ScriptRow> { it.isGlobalScript() }
                .thenByDescending { it.modified }
                .thenBy { it.packageName }
        )

        return Loaded(
            scope = scope,
            scripts = scripts,
            rootNeeded = rawScripts == null
        )
    }

    /**
     * The state is moved here, in memory, the moment a switch is touched: the list on the page
     * is the switch's truth, so the row answers the finger at once. The files only catch up
     * after, and every writer draws the newest state at the moment it runs, so whatever the
     * order the queued writes take, the last one is the last state and the files always
     * converge on the screen. A failed write brings the page back from the files: what the
     * module will see is the truth, so a row that could not be written bounces back to it.
     */
    private val fileLock = Mutex()

    /** Switches one app in the allowlist, keeping the comments the file already holds. */
    fun setInScope(item: ScopeRow, enabled: Boolean) {
        _state.update { state ->
            state.copy(scope = state.scope.map { row ->
                if (row.packageName == item.packageName) row.copy(inScope = enabled) else row
            })
        }

        queueFileWrite(
            EditingTheModuleScopeOrScriptsNeedsRootTheAppRunsSuAndNoSuWaf6ea16(),
            RootAccessWasDeniedAllowRootForFkiabInYourRootManagerThenRetd6a4d0()
        ) { state ->
            val current = readFile(allowlistFile())

            if (current == null) {
                null // no su to write with: the failure message the caller holds answers
            } else {
                val comments = current.text.split(newline())
                    .filter { it.trim().startsWith(s01abfc()) }
                writeNames(
                    allowlistFile(),
                    comments + state.scope.filter { row -> row.inScope }.map { row -> row.packageName }
                )
            }
        }
    }

    /** Switches one script off on its own side: its name goes into that side's list. */
    fun setScriptEnabled(item: ScriptRow, enabled: Boolean) {
        _state.update { state ->
            state.copy(scripts = state.scripts.map { row ->
                if (row.kind == item.kind && row.packageName == item.packageName)
                    row.copy(enabled = enabled)
                else row
            })
        }

        queueFileWrite(
            EditingTheModuleScopeOrScriptsNeedsRootTheAppRunsSuAndNoSuWaf6ea16(),
            RootAccessWasDeniedAllowRootForFkiabInYourRootManagerThenRetd6a4d0()
        ) { state ->
            writeNames(
                disabledFile(item.kind),
                state.scripts.filter { row -> row.kind == item.kind && !row.enabled }
                    .map { row -> row.packageName }
            )
        }
    }

    /**
     * Runs one whole file rewrite once the earlier ones are done, from whatever the state is
     * by then: no old snapshot of the switches can win over a new one, and the screen never
     * waits for any of it. The body answers with the shell's run, or null when there was no
     * su to make one; either way the caller is told what went wrong and the page reloads.
     */
    private fun queueFileWrite(
        missing: String,
        denied: String,
        write: suspend (UiState) -> SuRun?
    ) {
        viewModelScope.launch {
            val problem = withContext(Dispatchers.IO) {
                fileLock.withLock {
                    val run = write(_state.value)
                    failure(run, missing, denied)
                }
            }

            if (problem != null) {
                _rootProblem.trySend(problem)
                refresh()
            }
        }
    }

    override fun onCleared() {
        stopLogcatStreaming()
        super.onCleared()
    }

    companion object {
        /** How many lines of the log the buffer holds: the newest stay, the oldest go. */
        private const val LOG_LINES = 2000
    }

}
