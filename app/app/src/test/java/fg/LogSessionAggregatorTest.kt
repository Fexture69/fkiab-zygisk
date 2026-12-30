package fg

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotEquals
import org.junit.Assert.assertTrue
import org.junit.Test

class LogSessionAggregatorTest {

    @Test
    fun groupsProcessSessionsAndTreatsSkipsAsNormalNotErrors() {
        val agg = LogSessionAggregator()
        val snap = agg.appendLines(
            listOf(
                "I/FKIAB-ZYGISK: onload pid=14613",
                "I/FKIAB-ZYGISK: syscheck: com.samsung.android.sdk.ocr codePath=/system/app/OCR -> SYSTEM (blocked)",
                "I/FKIAB-ZYGISK: postAppSpecialize 'com.samsung.android.sdk.ocr' pid=14613",
                "I/FKIAB-ZYGISK: user-apps-only: skipping system/special app 'com.samsung.android.sdk.ocr' -- no activation",
                "I/FKIAB-ZYGISK: onload pid=14656",
                "I/FKIAB-ZYGISK: syscheck: com.samsung.android.app.smartcapture codePath=/data/app/x -> user (allowed)",
                "I/FKIAB-ZYGISK: postAppSpecialize 'com.samsung.android.app.smartcapture' pid=14656",
                "I/FKIAB-ZYGISK: activation skipped for com.samsung.android.app.smartcapture: not in /data/local/fkiab/target_packages.txt",
            ),
            receiptTimeMs = 1_700_000_000_000L,
        )

        assertEquals(2, snap.groups.size)
        assertEquals(8, snap.totalLines)

        val g1 = snap.groups[0]
        assertEquals(14613, g1.pid)
        assertEquals("com.samsung.android.sdk.ocr", g1.packageName)
        assertEquals(LogGroupOutcome.SKIPPED, g1.outcome)
        assertFalse(g1.hasErrorOrWarn)

        val g2 = snap.groups[1]
        assertEquals(14656, g2.pid)
        assertEquals("com.samsung.android.app.smartcapture", g2.packageName)
        assertEquals(LogGroupOutcome.SKIPPED, g2.outcome)
        assertFalse(g2.hasErrorOrWarn)

        // Errors filter must NOT treat normal skipped sessions as errors.
        assertTrue(LogSessionAggregator.filterGroups(snap.groups, LogFilter.ERRORS).isEmpty())
    }

    @Test
    fun reusedPidStartsSeparateSessionOnNewOnload() {
        val agg = LogSessionAggregator()
        val snap = agg.appendLines(
            listOf(
                "I/FKIAB-ZYGISK: onload pid=5000",
                "I/FKIAB-ZYGISK: postAppSpecialize 'com.example.one' pid=5000",
                "I/FKIAB-ZYGISK: onload pid=5000",
                "I/FKIAB-ZYGISK: postAppSpecialize 'com.example.two' pid=5000",
            ),
            receiptTimeMs = 1_700_000_001_000L,
        )

        assertEquals(2, snap.groups.size)
        assertNotEquals(snap.groups[0].id, snap.groups[1].id)
        assertEquals("com.example.one", snap.groups[0].packageName)
        assertEquals("com.example.two", snap.groups[1].packageName)
    }

    @Test
    fun recordsTargetActivationEvidenceAndFiltersJsAndErrors() {
        val agg = LogSessionAggregator()
        val snap = agg.appendLines(
            listOf(
                "I/FKIAB-ZYGISK: onload pid=9001",
                "I/FKIAB-ZYGISK: postAppSpecialize 'com.monkeyibrow.worldsoccerchamps' pid=9001",
                "I/FKIAB-ZYGISK: App detected: com.monkeyibrow.worldsoccerchamps",
                "I/FKIAB-ZYGISK: js ready latch OK (42 ms)",
                "I/FKIAB-JS: billing hook installed",
                "E/FKIAB-JS: unexpected null response",
            ),
            receiptTimeMs = 1_700_000_002_000L,
        )

        val jsOnly = LogSessionAggregator.filterGroups(snap.groups, LogFilter.JS)
        assertEquals(1, jsOnly.size)
        assertEquals(1, jsOnly[0].lines.size)
        assertTrue(jsOnly[0].lines[0].raw.contains("billing hook installed"))

        val errOnly = LogSessionAggregator.filterGroups(snap.groups, LogFilter.ERRORS)
        assertEquals(1, errOnly.size)
        assertEquals(1, errOnly[0].lines.size)
        assertTrue(errOnly[0].lines[0].raw.contains("unexpected null response"))

        val ev = snap.evidence["com.monkeyibrow.worldsoccerchamps"]
        assertEquals(ActivationOutcome.ERROR, ev?.outcome)
    }

    @Test
    fun ringBufferEvictsOldestLinesAndMarksTrimmed() {
        val agg = LogSessionAggregator(maxLines = 5, maxBytes = 100_000, maxLinesPerChunk = 10)
        val lines = (1..8).map { "I/FKIAB-ZYGISK: line $it" }
        val snap = agg.appendLines(lines, receiptTimeMs = 1_700_000_003_000L)

        assertEquals(5, snap.totalLines)
        assertTrue(snap.bufferTrimmed)
        val raw = agg.rawText()
        assertFalse(raw.contains("line 1"))
        assertTrue(raw.contains("line 4"))
        assertTrue(raw.contains("line 8"))
    }
}
