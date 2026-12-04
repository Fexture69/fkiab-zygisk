package fg

import android.content.Context
import android.content.Intent
import android.graphics.drawable.Drawable
import com.fkiab.zygisk.*
import com.fkiab.zygisk.comFkiabZygisk
import com.fkiab.zygisk.global
import com.fkiab.zygisk.globalJs
import com.fkiab.zygisk.user_script
import com.fkiab.zygisk.userScriptJs

/**
 * What the two pages of this app show: the apps the Scope page can put on the module's allowlist
 * and the script files the Scripts page lists. Both are read from the device each time the app
 * looks at them, nothing about them is kept between one look and the next.
 */

/** One app the Scope page offers. */
data class ScopeRow(
    val packageName: String,
    val label: String,
    // the module may run inside this app: its name sits on the allowlist
    val inScope: Boolean,
)

/** One script file the module has, on the bundled or the user side. */
data class ScriptRow(
    val kind: String,
    // the package the script runs inside, `global` for the script that runs everywhere,
    // `user_script` for the one the user wrote that runs in every allowlisted app
    val packageName: String,
    val enabled: Boolean,
    val size: Long,
    // the moment its contents were last written, epoch millis: `// modified-at:` read as UTC
    // for a bundled script, the file's own time for one the user wrote, and zero when a
    // bundled script says none, which sorts it to the bottom
    val modified: Long,
    val modifiedAt: String,
    // what the script's own header block says about it: nothing when it says none
    val description: String?,
    val url: String?,
)

/** The bundled `global.js`: the runtime needs it first, so its row pins to the bottom. */
fun ScriptRow.isGlobalScript(): Boolean = kind == bundled() && packageName == global()

/** One app the new script dialog offers. */
data class AppChoice(val label: String, val packageName: String)

/**
 * The apps the Scope page can list: everything the launcher would show, except this app, which is
 * never a target of itself.
 */
fun launcherApps(context: Context): List<String> {
    val launchable = Intent(Intent.ACTION_MAIN).addCategory(Intent.CATEGORY_LAUNCHER)

    return context.packageManager.queryIntentActivities(launchable, 0).mapNotNull { entry ->
        entry.activityInfo?.packageName
    }.filter { it != comFkiabZygisk() }.distinct()
}

/** Row label: the app's own name when it is installed, its package name otherwise. */
fun scopeLabel(context: Context, packageName: String): String {
    return try {
        context.packageManager.getApplicationLabel(
            context.packageManager.getApplicationInfo(packageName, 0)
        ).toString()
    } catch (e: Exception) {
        // not installed: there is no name to ask for
        packageName
    }
}

/** The app's icon, or nothing while it is not installed. */
fun appIcon(context: Context, packageName: String): Drawable? {
    return try {
        context.packageManager.getApplicationIcon(packageName)
    } catch (e: Exception) {
        // not installed: the row keeps the icon it was given
        null
    }
}

/** The label of a script row: the app the script runs inside, or one of the two scripts that run over more than one app by name. */
fun scriptLabel(context: Context, packageName: String): String =
    when (packageName) {
        global() -> globalJs()
        user_script() -> userScriptJs()
        else -> scopeLabel(context, packageName)
    }

/**
 * The apps the new script dialog offers: the one script the user wrote that runs inside every
 * allowlisted app comes first, then the apps by name. The module's own scripts are not offered
 * because the user cannot rewrite them.
 */
fun scriptChoices(context: Context, packages: List<String>): List<AppChoice> {
    val rest = packages.distinct().filter { it != global() && it != user_script() }
        .map { AppChoice(label = scopeLabel(context, it), packageName = it) }
        .sortedBy { it.label.lowercase() }

    return listOf(AppChoice(label = userScriptJs(), packageName = user_script())) + rest
}
