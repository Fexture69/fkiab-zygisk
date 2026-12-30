package fg

enum class RootStatus {
    CHECKING,
    GRANTED,
    DENIED,
    MISSING_SU,
}

enum class LogSeverity {
    INFO,
    WARN,
    ERROR,
    JS,
    OTHER,
}

enum class LogGroupOutcome {
    ACTIVATED,
    SKIPPED,
    ERROR,
    WARN,
    JS,
    INFO,
}

enum class LogFilter {
    ALL,
    JS,
    ERRORS,
}

enum class StreamConnectionState {
    WAITING,
    LIVE,
    ROOT_REQUIRED,
    ERROR,
}

enum class ActivationOutcome {
    CONFIRMED,
    SKIPPED,
    ERROR,
    OBSERVED,
}

data class TargetEvidence(
    val packageName: String,
    val outcome: ActivationOutcome,
    val detail: String,
    val observedAtMs: Long,
    val pid: Int? = null,
)

sealed interface ModuleActivityState {
    data object NotVerified : ModuleActivityState
    data class Responding(
        val lastObservedMs: Long,
        val lastPackage: String?,
        val lastOutcome: LogGroupOutcome,
    ) : ModuleActivityState

    data object Unavailable : ModuleActivityState
}

sealed interface ScopeUiState {
    data class Ready(val selected: Boolean) : ScopeUiState
    data class Updating(val previous: Boolean, val requested: Boolean) : ScopeUiState
    data class Failed(val previous: Boolean, val message: String) : ScopeUiState
    data class Unavailable(val reason: String) : ScopeUiState
}

sealed interface ScriptToggleState {
    data class Ready(val enabled: Boolean) : ScriptToggleState
    data class Updating(val previous: Boolean, val requested: Boolean) : ScriptToggleState
    data class Failed(val previous: Boolean, val message: String) : ScriptToggleState
    data class Unavailable(val reason: String) : ScriptToggleState
}

data class LogEvent(
    val id: Long,
    val receiptTimeMs: Long,
    val raw: String,
    val severity: LogSeverity,
    val tag: String,
    val message: String,
    val pid: Int?,
    val packageName: String?,
)

data class LogGroupItem(
    val id: Long,
    val sessionId: Long,
    val pid: Int?,
    val packageName: String?,
    val outcome: LogGroupOutcome,
    val summary: String?,
    val firstReceiptMs: Long,
    val lastReceiptMs: Long,
    val lines: List<LogEvent>,
    val chunkIndex: Int = 0,
    val totalChunks: Int = 1,
    val hasJs: Boolean = false,
    val hasErrorOrWarn: Boolean = false,
)

/**
 * Pure, bounded log-stream aggregator that parses FKIAB-ZYGISK and FKIAB-JS logcat lines into
 * chronological process sessions without ever conflating PIDs across restarts or treating
 * normal skipped apps as errors.
 */
class LogSessionAggregator(
    private val maxLines: Int = DEFAULT_MAX_LINES,
    private val maxBytes: Int = DEFAULT_MAX_BYTES,
    private val maxLinesPerChunk: Int = DEFAULT_CHUNK_LINES,
) {
    private class MutableSession(
        val sessionId: Long,
        var pid: Int?,
        var packageName: String?,
        var outcome: LogGroupOutcome,
        var summary: String?,
        val firstReceiptMs: Long,
        var lastReceiptMs: Long,
        val events: ArrayDeque<LogEvent> = ArrayDeque(),
        var finalized: Boolean = false,
    )

    private val sessions = ArrayDeque<MutableSession>()
    private var nextEventId = 1L
    private var nextSessionId = 1L
    private var totalLines = 0
    private var totalBytes = 0
    private var trimmed = false
    private val evidence = LinkedHashMap<String, TargetEvidence>()
    private var lastActivityMs: Long? = null
    private var lastActivityPackage: String? = null
    private var lastActivityOutcome: LogGroupOutcome = LogGroupOutcome.INFO

    data class Snapshot(
        val groups: List<LogGroupItem>,
        val totalLines: Int,
        val lastEventId: Long,
        val bufferTrimmed: Boolean,
        val evidence: Map<String, TargetEvidence>,
        val lastObservedMs: Long?,
        val lastObservedPackage: String?,
        val lastObservedOutcome: LogGroupOutcome,
    )

    fun appendLines(rawLines: List<String>, receiptTimeMs: Long): Snapshot {
        for (raw in rawLines) {
            if (raw.isEmpty()) continue
            val event = parseLine(nextEventId++, raw, receiptTimeMs)
            ingest(event)
        }
        trimToBudget()
        return snapshot()
    }

    fun clearDisplayBuffer(): Snapshot {
        sessions.clear()
        totalLines = 0
        totalBytes = 0
        trimmed = false
        return snapshot()
    }

    fun clearAll(): Snapshot {
        sessions.clear()
        totalLines = 0
        totalBytes = 0
        trimmed = false
        evidence.clear()
        lastActivityMs = null
        lastActivityPackage = null
        lastActivityOutcome = LogGroupOutcome.INFO
        return snapshot()
    }

    fun rawText(): String {
        val sb = StringBuilder()
        var first = true
        for (session in sessions) {
            for (ev in session.events) {
                if (!first) sb.append('\n')
                first = false
                sb.append(ev.raw)
            }
        }
        return sb.toString()
    }

    fun snapshot(): Snapshot {
        val out = ArrayList<LogGroupItem>(sessions.size)
        for (session in sessions) {
            if (session.events.isEmpty()) continue
            val allLines = session.events.toList()
            val totalChunks = ((allLines.size - 1) / maxLinesPerChunk) + 1
            for (chunkIndex in 0 until totalChunks) {
                val from = chunkIndex * maxLinesPerChunk
                val to = minOf(from + maxLinesPerChunk, allLines.size)
                val slice = allLines.subList(from, to)
                val hasJs = slice.any { it.severity == LogSeverity.JS }
                val hasErr = slice.any { it.severity == LogSeverity.ERROR || it.severity == LogSeverity.WARN }
                out.add(
                    LogGroupItem(
                        id = session.sessionId * CHUNK_ID_STRIDE + chunkIndex,
                        sessionId = session.sessionId,
                        pid = session.pid,
                        packageName = session.packageName,
                        outcome = session.outcome,
                        summary = session.summary,
                        firstReceiptMs = slice.first().receiptTimeMs,
                        lastReceiptMs = slice.last().receiptTimeMs,
                        lines = slice,
                        chunkIndex = chunkIndex,
                        totalChunks = totalChunks,
                        hasJs = hasJs,
                        hasErrorOrWarn = hasErr,
                    )
                )
            }
        }
        return Snapshot(
            groups = out,
            totalLines = totalLines,
            lastEventId = nextEventId - 1,
            bufferTrimmed = trimmed,
            evidence = HashMap(evidence),
            lastObservedMs = lastActivityMs,
            lastObservedPackage = lastActivityPackage,
            lastObservedOutcome = lastActivityOutcome,
        )
    }

    private fun ingest(event: LogEvent) {
        val isModuleTag = event.tag == TAG_ZYGISK || event.tag == TAG_JS
        val isOnload = isOnloadLine(event.message)

        val targetSession: MutableSession = when {
            isOnload -> createSession(event)
            else -> {
                val current = sessions.lastOrNull()
                if (current != null && canAttach(current, event)) {
                    current
                } else {
                    createSession(event)
                }
            }
        }

        targetSession.events.addLast(event)
        targetSession.lastReceiptMs = event.receiptTimeMs
        if (targetSession.pid == null && event.pid != null) {
            targetSession.pid = event.pid
        }
        if (targetSession.packageName == null && event.packageName != null) {
            targetSession.packageName = event.packageName
        }

        updateSessionOutcome(targetSession, event)

        totalLines += 1
        totalBytes += event.raw.length * 2 + 64

        if (isModuleTag) {
            lastActivityMs = event.receiptTimeMs
            lastActivityPackage = targetSession.packageName ?: lastActivityPackage
            lastActivityOutcome = targetSession.outcome
            recordEvidence(targetSession, event)
        }
    }

    private fun createSession(event: LogEvent): MutableSession {
        val initialOutcome = when (event.severity) {
            LogSeverity.ERROR -> LogGroupOutcome.ERROR
            LogSeverity.WARN -> LogGroupOutcome.WARN
            LogSeverity.JS -> LogGroupOutcome.JS
            else -> LogGroupOutcome.INFO
        }
        val session = MutableSession(
            sessionId = nextSessionId++,
            pid = event.pid,
            packageName = event.packageName,
            outcome = initialOutcome,
            summary = null,
            firstReceiptMs = event.receiptTimeMs,
            lastReceiptMs = event.receiptTimeMs,
        )
        sessions.addLast(session)
        return session
    }

    private fun canAttach(current: MutableSession, event: LogEvent): Boolean {
        if (current.finalized) return false
        if (current.events.size >= MAX_SESSION_EVENTS) return false

        // Do not merge different PIDs into the same process session.
        if (current.pid != null && event.pid != null && current.pid != event.pid) return false

        // Do not merge different packages into the same process session.
        if (current.packageName != null && event.packageName != null &&
            current.packageName != event.packageName
        ) {
            return false
        }

        // If the current group has neither PID nor package and isn't a recent module burst, avoid guessing.
        if (current.pid == null && current.packageName == null &&
            event.receiptTimeMs - current.lastReceiptMs > UNGROUPED_BURST_MS
        ) {
            return false
        }

        return true
    }

    private fun updateSessionOutcome(session: MutableSession, event: LogEvent) {
        val msg = event.message

        if (event.severity == LogSeverity.ERROR) {
            session.outcome = LogGroupOutcome.ERROR
            session.summary = msg.take(96)
            return
        }

        when {
            msg.contains("SYSTEM (blocked)", ignoreCase = true) -> {
                if (session.outcome != LogGroupOutcome.ERROR) {
                    session.outcome = LogGroupOutcome.SKIPPED
                    session.summary = "System app skipped"
                }
            }

            msg.contains("skipping system/special app", ignoreCase = true) -> {
                if (session.outcome != LogGroupOutcome.ERROR) {
                    session.outcome = LogGroupOutcome.SKIPPED
                    session.summary = "System app skipped"
                    session.finalized = true
                }
            }

            msg.contains("activation skipped", ignoreCase = true) -> {
                if (session.outcome != LogGroupOutcome.ERROR) {
                    session.outcome = LogGroupOutcome.SKIPPED
                    session.summary = when {
                        msg.contains("not in", ignoreCase = true) -> "Not in scope"
                        msg.contains("missing", ignoreCase = true) -> "Allowlist unavailable"
                        else -> "Activation skipped"
                    }
                    session.finalized = true
                }
            }

            msg.contains("Injection disabled for", ignoreCase = true) -> {
                if (session.outcome != LogGroupOutcome.ERROR) {
                    session.outcome = LogGroupOutcome.SKIPPED
                    session.summary = "Injection disabled"
                    session.finalized = true
                }
            }

            msg.startsWith("App detected:") ||
                msg.contains("early onCreate hook installed", ignoreCase = true) ||
                msg.contains("early2: Instrumentation.callApplicationOnCreate hook installed", ignoreCase = true) ||
                msg.contains("js ready latch OK", ignoreCase = true) ||
                msg.contains("step2: gum path finished", ignoreCase = true) ||
                msg.contains("Process init completed", ignoreCase = true) ||
                msg.contains("Injected ", ignoreCase = false) -> {
                if (session.outcome != LogGroupOutcome.ERROR) {
                    session.outcome = LogGroupOutcome.ACTIVATED
                    session.summary = when {
                        msg.contains("js ready latch OK", ignoreCase = true) ||
                            msg.contains("step2: gum path finished", ignoreCase = true) -> "Scripts loaded"
                        msg.contains("hook installed", ignoreCase = true) -> "Hooks installed"
                        else -> "Activation confirmed"
                    }
                }
            }

            event.severity == LogSeverity.JS -> {
                if (session.outcome == LogGroupOutcome.INFO) {
                    session.outcome = LogGroupOutcome.JS
                    session.summary = "Script output"
                } else if (session.outcome == LogGroupOutcome.ACTIVATED && session.summary == null) {
                    session.summary = "Scripts running"
                }
            }

            event.severity == LogSeverity.WARN -> {
                if (session.outcome == LogGroupOutcome.INFO) {
                    session.outcome = LogGroupOutcome.WARN
                    session.summary = msg.take(96)
                }
            }
        }
    }

    private fun recordEvidence(session: MutableSession, event: LogEvent) {
        val pkg = session.packageName ?: return
        val outcome = when (session.outcome) {
            LogGroupOutcome.ACTIVATED -> ActivationOutcome.CONFIRMED
            LogGroupOutcome.SKIPPED -> ActivationOutcome.SKIPPED
            LogGroupOutcome.ERROR -> ActivationOutcome.ERROR
            LogGroupOutcome.JS -> ActivationOutcome.CONFIRMED
            LogGroupOutcome.WARN, LogGroupOutcome.INFO -> ActivationOutcome.OBSERVED
        }
        val detail = session.summary ?: event.message.take(96)
        evidence[pkg] = TargetEvidence(
            packageName = pkg,
            outcome = outcome,
            detail = detail,
            observedAtMs = event.receiptTimeMs,
            pid = session.pid,
        )
    }

    private fun trimToBudget() {
        while ((totalLines > maxLines || totalBytes > maxBytes) && sessions.isNotEmpty()) {
            val oldest = sessions.first()
            val removed = oldest.events.removeFirstOrNull()
            if (removed != null) {
                totalLines -= 1
                totalBytes -= (removed.raw.length * 2 + 64)
                trimmed = true
            }
            if (oldest.events.isEmpty()) {
                sessions.removeFirst()
            }
        }
    }

    companion object {
        const val TAG_ZYGISK = "FKIAB-ZYGISK"
        const val TAG_JS = "FKIAB-JS"
        const val DEFAULT_MAX_LINES = 5000
        const val DEFAULT_MAX_BYTES = 2 * 1024 * 1024
        const val DEFAULT_CHUNK_LINES = 40
        private const val MAX_SESSION_EVENTS = 400
        private const val UNGROUPED_BURST_MS = 1500L
        private const val CHUNK_ID_STRIDE = 1000L

        private val TAG_PREFIX_REGEX = Regex("^([VDIWEFA])/([^:]+):\\s?(.*)$")
        private val PID_REGEX = Regex("\\bpid=(\\d+)\\b|\\bPID:\\s*(\\d+)\\b")
        private val QUOTED_PKG_REGEX = Regex("'([a-zA-Z0-9_]+(?:\\.[a-zA-Z0-9_]+)+)'")
        private val SYSCHECK_PKG_REGEX = Regex("syscheck:\\s+([a-zA-Z0-9_]+(?:\\.[a-zA-Z0-9_]+)+)\\b")
        private val SKIPPED_PKG_REGEX = Regex("activation skipped for\\s+([a-zA-Z0-9_]+(?:\\.[a-zA-Z0-9_]+)+):")
        private val DETECTED_PKG_REGEX = Regex("(?:App detected:|Injection disabled for|Process init (?:completed|wait timed out) for|Wait for process to complete init for)\\s+([a-zA-Z0-9_]+(?:\\.[a-zA-Z0-9_]+)+)")

        fun parseLine(id: Long, raw: String, receiptTimeMs: Long): LogEvent {
            val match = TAG_PREFIX_REGEX.find(raw)
            val level = match?.groupValues?.get(1) ?: ""
            val tag = match?.groupValues?.get(2)?.trim() ?: ""
            val message = match?.groupValues?.get(3) ?: raw

            val severity = when {
                level == "E" || level == "F" || level == "A" -> LogSeverity.ERROR
                level == "W" -> LogSeverity.WARN
                tag == TAG_JS -> LogSeverity.JS
                level == "I" || level == "D" || level == "V" -> LogSeverity.INFO
                raw.contains(" E ") -> LogSeverity.ERROR
                raw.contains(" W ") -> LogSeverity.WARN
                raw.contains(TAG_JS) -> LogSeverity.JS
                else -> LogSeverity.OTHER
            }

            val pidMatch = PID_REGEX.find(message)
            val pid = (pidMatch?.groupValues?.get(1)?.takeIf { it.isNotEmpty() }
                ?: pidMatch?.groupValues?.get(2)?.takeIf { it.isNotEmpty() })
                ?.toIntOrNull()

            val pkg = extractPackageName(message)

            return LogEvent(
                id = id,
                receiptTimeMs = receiptTimeMs,
                raw = raw,
                severity = severity,
                tag = tag,
                message = message,
                pid = pid,
                packageName = pkg,
            )
        }

        private fun isOnloadLine(message: String): Boolean =
            message.startsWith("onload ") || message.startsWith("v7a stub onload ")

        private fun extractPackageName(message: String): String? {
            QUOTED_PKG_REGEX.find(message)?.groupValues?.get(1)?.let { return it }
            SYSCHECK_PKG_REGEX.find(message)?.groupValues?.get(1)?.let { return it }
            SKIPPED_PKG_REGEX.find(message)?.groupValues?.get(1)?.let { return it }
            DETECTED_PKG_REGEX.find(message)?.groupValues?.get(1)?.let { return it }
            return null
        }

        fun filterGroups(groups: List<LogGroupItem>, filter: LogFilter): List<LogGroupItem> {
            return when (filter) {
                LogFilter.ALL -> groups
                LogFilter.JS -> groups.mapNotNull { group ->
                    val jsLines = group.lines.filter { it.severity == LogSeverity.JS }
                    if (jsLines.isEmpty()) null else group.copy(lines = jsLines, hasJs = true)
                }

                LogFilter.ERRORS -> groups.mapNotNull { group ->
                    val errLines = group.lines.filter {
                        it.severity == LogSeverity.ERROR || it.severity == LogSeverity.WARN
                    }
                    if (errLines.isEmpty()) null else group.copy(lines = errLines, hasErrorOrWarn = true)
                }
            }
        }
    }
}
