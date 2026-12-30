package fg

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class ModuleFilesAndUrlTest {

    @Test
    fun parseEndMarkerMatchesExactNonceAndExitCode() {
        val token = "@deadbeef_7@"
        assertEquals(0, parseEndMarker("@deadbeef_7@ 0", token))
        assertEquals(127, parseEndMarker("@deadbeef_7@ 127", token))
        assertNull(parseEndMarker("@7@ 0", token))
        assertNull(parseEndMarker("prefix @deadbeef_7@ 0", token))
        assertNull(parseEndMarker("@deadbeef_7@ notanumber", token))
        assertNull(parseEndMarker("@deadbeef_7@", token))
    }

    @Test
    fun parseBackgroundPidIgnoresBareNumbersInOutput() {
        val prefix = "__PID_abc123:"
        // Bare numbers (like lines inside a user script) must NEVER be captured as a PID.
        assertNull(parseBackgroundPid("1234\n5678\n", prefix))
        assertNull(parseBackgroundPid("0\n-1\n", prefix))

        // Only lines carrying the session-scoped PID prefix are accepted.
        assertEquals(4242, parseBackgroundPid("noise\n1234\n__PID_abc123:4242\n", prefix))
        assertNull(parseBackgroundPid("__PID_other:4242\n", prefix))
        assertNull(parseBackgroundPid("__PID_abc123:0\n", prefix))
        assertNull(parseBackgroundPid("__PID_abc123:-5\n", prefix))
    }

    @Test
    fun shellQuoteEscapesSingleQuotesAndMetacharacters() {
        assertEquals("'/data/local/fkiab/foo.js'", shellQuote("/data/local/fkiab/foo.js"))
        assertEquals("'a'\\''b'", shellQuote("a'b"))
        assertEquals("'; rm -rf /; '", shellQuote("; rm -rf /; "))
    }

    @Test
    fun safeHttpUrlAllowsOnlyHttpAndHttpsWithHost() {
        assertTrue(isSafeHttpUrl("https://github.com/staleroot/fkiab-zygisk"))
        assertTrue(isSafeHttpUrl("http://example.com/page"))
        assertTrue(isSafeHttpUrl("  HTTPS://Play.Google.com/store/apps/details?id=foo  "))

        assertFalse(isSafeHttpUrl(""))
        assertFalse(isSafeHttpUrl("   "))
        assertFalse(isSafeHttpUrl("intent://scan/#Intent;scheme=zxing;end"))
        assertFalse(isSafeHttpUrl("file:///etc/passwd"))
        assertFalse(isSafeHttpUrl("javascript:alert(1)"))
        assertFalse(isSafeHttpUrl("tel:+1234567890"))
        assertFalse(isSafeHttpUrl("https:///no-host"))
    }

    @Test
    fun hostMatchesEnforcesLabelBoundaries() {
        assertTrue(hostMatches("github.com", "github.com"))
        assertTrue(hostMatches("raw.github.com", "github.com"))
        assertTrue(hostMatches("SUB.GitHub.Com", "github.com"))

        // Spoofed suffix without dot boundary must be rejected.
        assertFalse(hostMatches("evilgithub.com", "github.com"))
        assertFalse(hostMatches("notcafebazaar.ir", "cafebazaar.ir"))
        assertFalse(hostMatches("github.com.evil.org", "github.com"))
    }

    @Test
    fun modifiedOfParsesSupportedDateFormats() {
        val expectedMin = java.time.Instant.parse("2026-12-04T17:45:00Z").toEpochMilli()
        val expectedSec = java.time.Instant.parse("2026-12-04T17:45:05Z").toEpochMilli()
        assertEquals(expectedMin, modifiedOf("04/12/2026 17:45"))
        assertEquals(expectedMin, modifiedOf("2026-12-04 17:45"))
        assertEquals(expectedSec, modifiedOf("2026-12-04T17:45:05Z"))
        assertEquals(0L, modifiedOf(null))
        assertEquals(0L, modifiedOf(""))
        assertEquals(0L, modifiedOf("not a date"))
    }

    @Test
    fun lineNamesSkipsCommentsAndBlankLines() {
        val text = "\n# header comment\n  com.example.a  \n  # indented comment\ncom.example.b\n"
        assertEquals(listOf("com.example.a", "com.example.b"), lineNames(text))
    }
}
