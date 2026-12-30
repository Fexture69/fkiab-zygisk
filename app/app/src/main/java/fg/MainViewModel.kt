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
import com.fkiab.zygisk.amForceStop
import com.fkiab.zygisk.bundled
import com.fkiab.zygisk.comFkiabZygisk
import com.fkiab.zygisk.echo
import com.fkiab.zygisk.mkdirP
import com.fkiab.zygisk.newline
import com.fkiab.zygisk.pkillFLogcatVTagSFkiabZygiskVFkiabJsVLogcatBAllCLogcatVTagSFec793a
import com.fkiab.zygisk.s01abfc
import com.fkiab.zygisk.s6666cd
import com.fkiab.zygisk.sbc43aa
import com.fkiab.zygisk.space
import com.fkiab.zygisk.tailC
import com.fkiab.zygisk.user
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.channels.Channel
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.receiveAsFlow
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.isActive
import kotlinx.coroutines.launch
import kotlinx.coroutines.sync.Mutex
import kotlinx.coroutines.sync.withLock
import kotlinx.coroutines.withContext

data class UiState(
    val scope: List<ScopeRow> = emptyList(),
    val scripts: List<ScriptRow> = emptyList(),
    val scopeStates: Map<String, ScopeUiState> = emptyMap(),
    val scriptToggleStates: Map<String, ScriptToggleState> = emptyMap(),
    val rootStatus: RootStatus = RootStatus.CHECKING,
    val rootNeeded: Boolean = false,
    val isLoading: Boolean = true,
)

data class OutputState(
    val connection: StreamConnectionState = StreamConnectionState.WAITING,
    val errorDetail: String? = null,
    val groups: List<LogGroupItem> = emptyList(),
    val totalLines: Int = 0,
    val lastEventId: Long = 0L,
    val bufferTrimmed: Boolean = false,
    val filter: LogFilter = LogFilter.ALL,
    val isPaused: Boolean = false,
    val pausedSnapshot: List<LogGroupItem>? = null,
    val pausedAtEventId: Long = 0L,
    val pausedAtLineCount: Int = 0,
    val followTail: Boolean = true,
    val readingHistory: Boolean = false,
    val historyAnchorLineCount: Int = 0,
) {
    val displayedGroups: List<LogGroupItem>
        get() = if (isPaused && pausedSnapshot != null) pausedSnapshot else groups

    val unseenCount: Int
        get() = when {
            isPaused -> (totalLines - pausedAtLineCount).coerceAtLeast(0)
            readingHistory -> (totalLines - historyAnchorLineCount).coerceAtLeast(0)
            else -> 0
        }
}

class MainViewModel(application: Application) : AndroidViewModel(application) {

    private val aggregator = LogSessionAggregator()
    private val aggregatorLock = Any()

    private val _output = MutableStateFlow(OutputState())
    val output = _output.asStateFlow()

    private val _moduleActivity = MutableStateFlow<ModuleActivityState>(ModuleActivityState.NotVerified)
    val moduleActivity = _moduleActivity.asStateFlow()

    private val _targetEvidence = MutableStateFlow<Map<String, TargetEvidence>>(emptyMap())
    val targetEvidence = _targetEvidence.asStateFlow()

    /** Navigation request from child fragments or bottom sheets (e.g. Go to Scope / View Output). */
    private val _navigateToPage = Channel<Int>(Channel.BUFFERED)
    val navigateToPage = _navigateToPage.receiveAsFlow()

    /** Something a page could not do because of root: no su, or a request the manager denied. */
    private val _rootProblem = Channel<String>(Channel.BUFFERED)
    val rootProblem = _rootProblem.receiveAsFlow()

    private val _state = MutableStateFlow(UiState())
    val state = _state.asStateFlow()

    private var logcatJob: Job? = null

    fun requestNavigate(page: Int) {
        _navigateToPage.trySend(page)
    }

    fun updateRootStatusFromShell(rawStatus: String) {
        val mapped = when (rawStatus) {
            rootAccessAllowed() -> RootStatus.GRANTED
            checkingRoot() -> RootStatus.CHECKING
            rootAccessDenied() -> RootStatus.DENIED
            else -> RootStatus.MISSING_SU
        }
        _state.update { current ->
            val rootUnavailable = mapped == RootStatus.DENIED || mapped == RootStatus.MISSING_SU
            current.copy(
                rootStatus = mapped,
                rootNeeded = rootUnavailable || current.rootNeeded,
            )
        }
        if (mapped == RootStatus.DENIED || mapped == RootStatus.MISSING_SU) {
            _moduleActivity.value = ModuleActivityState.Unavailable
            _output.update { current ->
                if (current.groups.isEmpty()) {
                    current.copy(connection = StreamConnectionState.ROOT_REQUIRED)
                } else {
                    current
                }
            }
        }
    }

    /** Appends parsed lines into the bounded ring buffer and publishes batched UI snapshots. */
    fun addLogs(lines: List<String>) {
        if (lines.isEmpty()) return
        val now = System.currentTimeMillis()
        val snap = synchronized(aggregatorLock) {
            aggregator.appendLines(lines, now)
        }
        publishSnapshot(snap, markLive = true)
    }

    fun getLogs(): String = synchronized(aggregatorLock) { aggregator.rawText() }

    fun getVisibleLogs(): String {
        val current = _output.value
        val filtered = LogSessionAggregator.filterGroups(current.displayedGroups, current.filter)
        return filtered.joinToString("\n") { group ->
            group.lines.joinToString("\n") { it.raw }
        }
    }

    /** Clears only the local display buffer (never touches the Android system logcat buffer). */
    fun clearViewBuffer() {
        val snap = synchronized(aggregatorLock) { aggregator.clearDisplayBuffer() }
        _output.update { current ->
            current.copy(
                groups = snap.groups,
                totalLines = 0,
                bufferTrimmed = false,
                isPaused = false,
                pausedSnapshot = null,
                pausedAtEventId = snap.lastEventId,
                pausedAtLineCount = 0,
                readingHistory = false,
                historyAnchorLineCount = 0,
                followTail = true,
                connection = if (current.connection == StreamConnectionState.LIVE) {
                    StreamConnectionState.WAITING
                } else {
                    current.connection
                },
            )
        }
    }

    fun setOutputFilter(filter: LogFilter) {
        _output.update { it.copy(filter = filter) }
    }

    fun togglePause() {
        _output.update { current ->
            if (current.groups.isEmpty() && !current.isPaused) {
                return@update current
            }
            if (current.isPaused) {
                current.copy(
                    isPaused = false,
                    pausedSnapshot = null,
                    pausedAtLineCount = current.totalLines,
                    readingHistory = false,
                    historyAnchorLineCount = current.totalLines,
                    followTail = true,
                )
            } else {
                current.copy(
                    isPaused = true,
                    pausedSnapshot = current.groups,
                    pausedAtEventId = current.lastEventId,
                    pausedAtLineCount = current.totalLines,
                    followTail = false,
                )
            }
        }
    }

    fun setReadingHistory(reading: Boolean) {
        _output.update { current ->
            if (current.isPaused) return@update current
            if (reading == current.readingHistory) return@update current
            if (reading) {
                current.copy(
                    readingHistory = true,
                    followTail = false,
                    historyAnchorLineCount = current.totalLines,
                )
            } else {
                current.copy(
                    readingHistory = false,
                    followTail = true,
                    historyAnchorLineCount = current.totalLines,
                )
            }
        }
    }

    fun setFollowTail(follow: Boolean) {
        _output.update { current ->
            if (follow) {
                current.copy(
                    isPaused = false,
                    pausedSnapshot = null,
                    readingHistory = false,
                    followTail = true,
                    pausedAtLineCount = current.totalLines,
                    historyAnchorLineCount = current.totalLines,
                )
            } else {
                current.copy(
                    followTail = false,
                    readingHistory = !current.isPaused && current.groups.isNotEmpty(),
                    historyAnchorLineCount = current.totalLines,
                )
            }
        }
    }

    fun jumpToLatest() {
        setFollowTail(true)
    }

    private fun publishSnapshot(snap: LogSessionAggregator.Snapshot, markLive: Boolean) {
        _targetEvidence.value = snap.evidence
        val observedMs = snap.lastObservedMs
        if (observedMs != null) {
            _moduleActivity.value = ModuleActivityState.Responding(
                lastObservedMs = observedMs,
                lastPackage = snap.lastObservedPackage,
                lastOutcome = snap.lastObservedOutcome,
            )
        }

        _output.update { current ->
            val nextConnection = when {
                markLive && snap.groups.isNotEmpty() -> StreamConnectionState.LIVE
                else -> current.connection
            }
            current.copy(
                connection = nextConnection,
                errorDetail = if (markLive) null else current.errorDetail,
                groups = snap.groups,
                totalLines = snap.totalLines,
                lastEventId = snap.lastEventId,
                bufferTrimmed = snap.bufferTrimmed,
            )
        }
    }

    /**
     * Streams the module's log for the life of the app inside the shared root shell, batching
     * reads cleanly without opening a second su request.
     */
    fun startLogcatStreaming() {
        if (logcatJob != null) {
            return
        }

        logcatJob = viewModelScope.launch(Dispatchers.IO) {
            val file = appLogFile()

            run(mkdirP() + file.substringBeforeLast(s6666cd()))

            if (runBackground(pkillFLogcatVTagSFkiabZygiskVFkiabJsVLogcatBAllCLogcatVTagSFec793a(), file) == null) {
                _output.update {
                    it.copy(
                        connection = StreamConnectionState.ROOT_REQUIRED,
                        errorDetail = ReadingTheModuleLogNeedsRootTheAppRunsSuLogcatAndNoSuWasFoun944dea(),
                    )
                }
                return@launch
            }

            _output.update { current ->
                current.copy(
                    connection = if (current.groups.isEmpty()) StreamConnectionState.WAITING else StreamConnectionState.LIVE,
                    errorDetail = null,
                )
            }

            try {
                // Byte offset of the next unread byte in the log file.
                var read = 0L

                while (isActive) {
                    delay(POLL_INTERVAL_MS)

                    val fresh = run(tailC() + (read + 1) + space() + file + sbc43aa() + echo())
                        ?: continue

                    if (fresh.text.isEmpty()) continue

                    // tail -c takes BYTES, while String.length counts UTF-16
                    // units: advancing by text.length drifts one byte per extra
                    // UTF-8 byte (an accented char, an emoji) and then re-reads
                    // lines that were already shown. Count the bytes actually
                    // consumed, and stop at the last complete line: the
                    // trailing partial one is simply not consumed, so the next
                    // poll reads it again from the same offset (no duplication,
                    // and a character split across polls is never decoded as
                    // garbage).
                    val cut = fresh.text.lastIndexOf('\n')
                    if (cut < 0) {
                        // One line longer than the whole chunk: never advance
                        // would stall forever, so flush it as-is past a limit.
                        if (fresh.text.length > MAX_PARTIAL_LINE) {
                            addLogs(listOf(fresh.text))
                            read += fresh.text.toByteArray(Charsets.UTF_8).size
                        }
                        continue
                    }
                    val complete = fresh.text.substring(0, cut)
                    read += complete.toByteArray(Charsets.UTF_8).size + 1  // + the newline

                    val whole = complete.split('\n').filter { it.isNotEmpty() }
                    if (whole.isNotEmpty()) {
                        addLogs(whole)
                    }
                }
            } catch (_: CancellationException) {
                // Cancelled intentionally.
            } catch (e: Exception) {
                val msg = String.format(CouldNotReadTheLog1S(), e.message ?: e.javaClass.simpleName)
                _output.update { current ->
                    current.copy(
                        connection = StreamConnectionState.ERROR,
                        errorDetail = msg,
                    )
                }
            }
        }
    }

    fun stopLogcatStreaming() {
        logcatJob?.cancel()
        logcatJob = null
        stopBackground()
    }

    fun retryLogcatStreaming() {
        stopLogcatStreaming()
        clearViewBuffer()
        startLogcatStreaming()
    }

    fun forceStopApp(item: ScopeRow) {
        viewModelScope.launch(Dispatchers.IO) {
            run(amForceStop() + item.packageName)
        }
    }

    fun launchApp(item: ScopeRow): Boolean {
        val intent = getApplication<Application>().packageManager
            .getLaunchIntentForPackage(item.packageName) ?: return false
        return try {
            getApplication<Application>().startActivity(intent.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK))
            true
        } catch (_: Exception) {
            false
        }
    }

    /** Reads the module's files: the apps the Scope page offers and the scripts it has. */
    fun refresh() {
        viewModelScope.launch {
            val loaded = withContext(Dispatchers.IO) { load(getApplication<Application>()) }

            _state.update { current ->
                val rootBlocked = loaded.rootNeeded ||
                    current.rootStatus == RootStatus.DENIED ||
                    current.rootStatus == RootStatus.MISSING_SU
                val unavailableReason = getApplication<Application>().getString(R.string.fk_scope_root_denied)
                val scriptUnavailableReason = getApplication<Application>().getString(R.string.fk_scripts_root_denied)

                val nextScopeStates = loaded.scope.associate { row ->
                    val existing = current.scopeStates[row.packageName]
                    val next = when {
                        existing is ScopeUiState.Updating -> existing
                        rootBlocked -> ScopeUiState.Unavailable(unavailableReason)
                        else -> ScopeUiState.Ready(row.inScope)
                    }
                    row.packageName to next
                }

                val nextScriptStates = loaded.scripts.associate { row ->
                    val key = row.scriptKey()
                    val existing = current.scriptToggleStates[key]
                    val next = when {
                        existing is ScriptToggleState.Updating -> existing
                        rootBlocked -> ScriptToggleState.Unavailable(scriptUnavailableReason)
                        else -> ScriptToggleState.Ready(row.enabled)
                    }
                    key to next
                }

                current.copy(
                    scope = loaded.scope,
                    scripts = loaded.scripts,
                    scopeStates = nextScopeStates,
                    scriptToggleStates = nextScriptStates,
                    rootNeeded = loaded.rootNeeded,
                    isLoading = false,
                )
            }
        }
    }

    private class Loaded(
        val scope: List<ScopeRow>,
        val scripts: List<ScriptRow>,
        val rootNeeded: Boolean,
    )

    private fun load(context: Context): Loaded {
        val rawAllowlist = names(allowlistFile())
        val allowlisted = rawAllowlist.orEmpty()
        val scoped = allowlisted.toSet()

        val launchers = launcherApps(context)
        val launcherSet = launchers.toSet()
        val packages = launchers + allowlisted

        val scope = packages.map { packageName ->
            val installed = launcherSet.contains(packageName) || isAppInstalled(context, packageName)
            ScopeRow(
                packageName = packageName,
                label = scopeLabel(context, packageName),
                inScope = scoped.contains(packageName),
                isInstalled = installed,
            )
        }.filter { it.packageName != comFkiabZygisk() }
            .distinctBy { it.packageName }
            .sortedBy { it.label.lowercase() }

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
            compareBy<ScriptRow> { it.isGlobalScript() }
                .thenByDescending { it.modified }
                .thenBy { it.packageName }
        )

        return Loaded(
            scope = scope,
            scripts = scripts,
            rootNeeded = rawScripts == null,
        )
    }

    private val fileLock = Mutex()

    /**
     * Updates one app in the allowlist without displaying an optimistic switch state as committed:
     * enters ScopeUiState.Updating while writing, commits on success, or reverts with Failed on error.
     */
    fun setInScope(item: ScopeRow, requested: Boolean) {
        val currentState = _state.value.scopeStates[item.packageName]
        if (currentState is ScopeUiState.Updating || currentState is ScopeUiState.Unavailable) return

        val previous = item.inScope
        _state.update { state ->
            state.copy(
                scopeStates = state.scopeStates + (
                    item.packageName to ScopeUiState.Updating(previous = previous, requested = requested)
                )
            )
        }

        viewModelScope.launch {
            val problem = withContext(Dispatchers.IO) {
                fileLock.withLock {
                    val current = readFile(allowlistFile())
                    val run = if (current == null) {
                        null
                    } else {
                        val comments = current.text.split(newline())
                            .filter { it.trim().startsWith(s01abfc()) }
                        val committedSelected = _state.value.scope
                            .map { row ->
                                val rowSelected = if (row.packageName == item.packageName) {
                                    requested
                                } else {
                                    val pending = _state.value.scopeStates[row.packageName]
                                    if (pending is ScopeUiState.Updating) pending.requested else row.inScope
                                }
                                row.packageName to rowSelected
                            }
                            .filter { it.second }
                            .map { it.first }
                        writeNames(allowlistFile(), comments + committedSelected)
                    }
                    failure(
                        run,
                        EditingTheModuleScopeOrScriptsNeedsRootTheAppRunsSuAndNoSuWaf6ea16(),
                        RootAccessWasDeniedAllowRootForFkiabInYourRootManagerThenRetd6a4d0(),
                    )
                }
            }

            if (problem == null) {
                _state.update { state ->
                    val updatedScope = state.scope.mapNotNull { row ->
                        if (row.packageName != item.packageName) {
                            row
                        } else if (!requested && !row.isInstalled) {
                            // Uninstalled app removed from scope no longer belongs in the list.
                            null
                        } else {
                            row.copy(inScope = requested)
                        }
                    }
                    val nextStates = if (!requested && !item.isInstalled) {
                        state.scopeStates - item.packageName
                    } else {
                        state.scopeStates + (item.packageName to ScopeUiState.Ready(requested))
                    }
                    state.copy(scope = updatedScope, scopeStates = nextStates)
                }
            } else {
                val failMsg = getApplication<Application>().getString(R.string.fk_scope_write_failed)
                _state.update { state ->
                    state.copy(
                        scopeStates = state.scopeStates + (
                            item.packageName to ScopeUiState.Failed(previous = previous, message = failMsg)
                        )
                    )
                }
                _rootProblem.trySend(problem)
            }
        }
    }

    /**
     * Updates one script's enabled state without presenting an uncommitted optimistic state.
     */
    fun setScriptEnabled(item: ScriptRow, requested: Boolean) {
        val key = item.scriptKey()
        val currentState = _state.value.scriptToggleStates[key]
        if (currentState is ScriptToggleState.Updating || currentState is ScriptToggleState.Unavailable) return

        val previous = item.enabled
        _state.update { state ->
            state.copy(
                scriptToggleStates = state.scriptToggleStates + (
                    key to ScriptToggleState.Updating(previous = previous, requested = requested)
                )
            )
        }

        viewModelScope.launch {
            val problem = withContext(Dispatchers.IO) {
                fileLock.withLock {
                    val disabledNames = _state.value.scripts
                        .filter { row -> row.kind == item.kind }
                        .filter { row ->
                            val rowEnabled = if (row.packageName == item.packageName) {
                                requested
                            } else {
                                val pending = _state.value.scriptToggleStates[row.scriptKey()]
                                if (pending is ScriptToggleState.Updating) pending.requested else row.enabled
                            }
                            !rowEnabled
                        }
                        .map { it.packageName }

                    val run = writeNames(disabledFile(item.kind), disabledNames)
                    failure(
                        run,
                        EditingTheModuleScopeOrScriptsNeedsRootTheAppRunsSuAndNoSuWaf6ea16(),
                        RootAccessWasDeniedAllowRootForFkiabInYourRootManagerThenRetd6a4d0(),
                    )
                }
            }

            if (problem == null) {
                _state.update { state ->
                    state.copy(
                        scripts = state.scripts.map { row ->
                            if (row.kind == item.kind && row.packageName == item.packageName) {
                                row.copy(enabled = requested)
                            } else {
                                row
                            }
                        },
                        scriptToggleStates = state.scriptToggleStates + (
                            key to ScriptToggleState.Ready(requested)
                        ),
                    )
                }
            } else {
                val failMsg = getApplication<Application>().getString(R.string.fk_scripts_toggle_failed)
                _state.update { state ->
                    state.copy(
                        scriptToggleStates = state.scriptToggleStates + (
                            key to ScriptToggleState.Failed(previous = previous, message = failMsg)
                        )
                    )
                }
                _rootProblem.trySend(problem)
            }
        }
    }

    /** Deletes a user script and cleans up any stale disabled entry. */
    suspend fun deleteUserScript(packageName: String): String? = withContext(Dispatchers.IO) {
        fileLock.withLock {
            val res = removeFile(scriptFile(user(), packageName))
            if (res != null && res.code == 0) {
                val disabled = disabledFile(user())
                val current = names(disabled)
                if (current != null && current.contains(packageName)) {
                    writeNames(disabled, current.filterNot { it == packageName })
                }
            }
            failure(
                res,
                EditingTheModuleScopeOrScriptsNeedsRootTheAppRunsSuAndNoSuWaf6ea16(),
                RootAccessWasDeniedAllowRootForFkiabInYourRootManagerThenRetd6a4d0(),
            )
        }
    }

    /** Copies any script (bundled or user) into a target user script path. */
    suspend fun copyScriptToUser(source: ScriptRow, targetPackage: String): String? = withContext(Dispatchers.IO) {
        fileLock.withLock {
            val read = readFile(scriptFile(source.kind, source.packageName))
            if (read == null) {
                return@withLock EditingTheModuleScopeOrScriptsNeedsRootTheAppRunsSuAndNoSuWaf6ea16()
            }
            val written = writeText(scriptFile(user(), targetPackage), read.text)
            failure(
                written,
                EditingTheModuleScopeOrScriptsNeedsRootTheAppRunsSuAndNoSuWaf6ea16(),
                RootAccessWasDeniedAllowRootForFkiabInYourRootManagerThenRetd6a4d0(),
            )
        }
    }

    /** Saves imported JavaScript text to a user script. */
    suspend fun writeUserScript(targetPackage: String, content: String): String? = withContext(Dispatchers.IO) {
        fileLock.withLock {
            val written = writeText(scriptFile(user(), targetPackage), content)
            failure(
                written,
                EditingTheModuleScopeOrScriptsNeedsRootTheAppRunsSuAndNoSuWaf6ea16(),
                RootAccessWasDeniedAllowRootForFkiabInYourRootManagerThenRetd6a4d0(),
            )
        }
    }

    override fun onCleared() {
        stopLogcatStreaming()
        super.onCleared()
    }

    companion object {
        private const val POLL_INTERVAL_MS = 250L
        // A single log line longer than this is flushed even without a
        // newline, so a pathological line cannot stall the stream forever.
        private const val MAX_PARTIAL_LINE = 256 * 1024
    }
}
