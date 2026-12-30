package fg

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

class ScriptNameValidationTest {

    @Test
    fun acceptsPackageNamesAndTheModulesOwnScriptNames() {
        assertTrue(isValidScriptName("com.example.app"))
        assertTrue(isValidScriptName("com.kiloo.subwaysurf"))
        assertTrue(isValidScriptName("in.krosbits.musicolet"))
        assertTrue(isValidScriptName("global"))
        assertTrue(isValidScriptName("user_script"))
        assertTrue(isValidScriptName("il2cpp"))
        // a person's own words are allowed too: spaces, dashes, brackets
        assertTrue(isValidScriptName("my script"))
        assertTrue(isValidScriptName("my-script (v2)"))
    }

    @Test
    fun rejectsTraversalAndSeparators() {
        assertFalse(isValidScriptName("../module.prop"))
        assertFalse(isValidScriptName("../../modules/fkiab/module.prop"))
        assertFalse(isValidScriptName(".."))
        assertFalse(isValidScriptName("a/../b"))
        assertFalse(isValidScriptName("a/b"))
        assertFalse(isValidScriptName("a\\b"))
        assertFalse(isValidScriptName("..%2F..%2Fmodule.prop".replace("%2F", "/")))
    }

    @Test
    fun rejectsHiddenBlankLongAndControlNames() {
        assertFalse(isValidScriptName(""))
        assertFalse(isValidScriptName("   "))
        assertFalse(isValidScriptName(".hidden"))
        assertFalse(isValidScriptName(".js"))
        assertFalse(isValidScriptName("a\nb"))
        assertFalse(isValidScriptName("a\u0000b"))
        assertFalse(isValidScriptName("a".repeat(MAX_SCRIPT_NAME + 1)))
        assertTrue(isValidScriptName("a".repeat(MAX_SCRIPT_NAME)))
    }

    @Test
    fun scriptFileRejectsAnInvalidNameAndBuildsTheUsualPath() {
        assertEquals(
            "/data/local/fkiab/scripts/user/com.example.app.js",
            scriptFile("user", "com.example.app"),
        )
        assertEquals(
            "/data/local/fkiab/scripts/bundled/global.js",
            scriptFile("bundled", "global"),
        )

        val refused = listOf("..", "../module.prop", "../../modules/fkiab/module.prop", "", ".hidden")
        for (name in refused) {
            val threw = try {
                scriptFile("user", name)
                false
            } catch (_: IllegalArgumentException) {
                true
            }
            assertTrue("scriptFile must refuse $name", threw)
        }
    }

    @Test
    fun writablePathsAreTheModulesOwnTreeWithoutTraversal() {
        assertTrue(isWritableModulePath("/data/local/fkiab/scripts/user/com.example.app.js"))
        assertTrue(isWritableModulePath("/data/local/fkiab/scripts/bundled/global.js"))
        assertTrue(isWritableModulePath("/data/local/fkiab/scripts/user/disabled.txt"))
        assertTrue(isWritableModulePath("/data/local/fkiab/target_packages.txt"))
        assertTrue(isWritableModulePath("/data/local/fkiab/data/app.log"))

        assertFalse(isWritableModulePath("/data/adb/modules/fkiab/module.prop"))
        assertFalse(isWritableModulePath("/data/local/fkiab/../adb/modules/fkiab/module.prop"))
        assertFalse(isWritableModulePath("/data/local/fkiabX/scripts/user/a.js"))
        assertFalse(isWritableModulePath("/data/local/fkiab"))
        assertFalse(isWritableModulePath(""))
        assertFalse(isWritableModulePath("/data/local/fkiab/scripts/user/a\u0000b.js"))
    }

    @Test
    fun assertInsideScriptsThrowsOutsideTheTree() {
        assertInsideScripts("/data/local/fkiab/scripts/user/a.js")

        val threw = try {
            assertInsideScripts("/data/local/fkiab/../adb/modules/fkiab/module.prop")
            false
        } catch (_: IllegalArgumentException) {
            true
        }
        assertTrue(threw)
    }
}
