package fg

import android.content.Context
import android.content.Intent
import android.os.Bundle
import android.view.Menu
import android.view.MenuItem
import android.view.View
import android.widget.Toast
import androidx.appcompat.app.AppCompatActivity
import androidx.core.view.ViewCompat
import androidx.core.view.WindowCompat
import androidx.core.view.WindowInsetsCompat
import androidx.core.view.isVisible
import androidx.lifecycle.lifecycleScope
import com.fkiab.zygisk.AreYouSure
import com.fkiab.zygisk.Cancel
import com.fkiab.zygisk.CouldNotSaveTheScript
import com.fkiab.zygisk.Delete
import com.fkiab.zygisk.R
import com.fkiab.zygisk.Script_saved
import com.fkiab.zygisk.UserScriptRemoved
import com.fkiab.zygisk._js
import com.fkiab.zygisk.EditTheModuleScopeOrItsScriptsNeedsRootTheAppRunsSuForItAndTc64acc
import com.fkiab.zygisk.EditingTheModuleScopeOrScriptsNeedsRootTheAppRunsSuAndNoSuWaf6ea16
import com.fkiab.zygisk.RootAccessWasDeniedAllowRootForFkiabInYourRootManagerThenRetd6a4d0
import com.fkiab.zygisk.YesDeleteIt
import com.fkiab.zygisk.customScript
import com.fkiab.zygisk.customScriptRunningOnEveryApp
import com.fkiab.zygisk.global
import com.fkiab.zygisk.package_
import com.fkiab.zygisk.readonly_file
import com.fkiab.zygisk.user
import com.google.android.material.appbar.MaterialToolbar
import com.google.android.material.button.MaterialButton
import com.google.android.material.dialog.MaterialAlertDialogBuilder
import com.google.android.material.textfield.TextInputEditText
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext

class ScriptEditorActivity : AppCompatActivity() {

    private lateinit var input: TextInputEditText
    private var packageName: String = ""
    /** Set when a script the module ships is only being looked at: shown, scrollable, never editable. */
    private var viewFile: String? = null
    private var file: String = ""

    private val readOnly: Boolean get() = viewFile != null

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        setContentView(R.layout.activity_editor)

        val root = findViewById<View>(R.id.editorRoot)
        WindowCompat.getInsetsController(window, root).apply {
            isAppearanceLightStatusBars = false
            isAppearanceLightNavigationBars = false
        }
        // Keep the save button above the keyboard instead of behind it.
        ViewCompat.setOnApplyWindowInsetsListener(root) { view, insets ->
            val bars = insets.getInsets(WindowInsetsCompat.Type.systemBars() or WindowInsetsCompat.Type.ime())
            view.setPadding(bars.left, bars.top, bars.right, bars.bottom)
            insets
        }

        viewFile = intent.getStringExtra(readonly_file())
        packageName = intent.getStringExtra(package_()) ?: ""

        file = viewFile ?: scriptFile(user(), packageName)

        val toolbar = findViewById<MaterialToolbar>(R.id.editorToolbar)
        setSupportActionBar(toolbar)
        supportActionBar?.title = when {
            readOnly -> file
            packageName == global() -> global()
            else -> scriptLabel(this, packageName)
        }
        supportActionBar?.subtitle = when {
            readOnly -> null
            packageName == global() -> customScript()
            else -> packageName
        }
        toolbar.setNavigationOnClickListener { finish() }

        input = findViewById(R.id.editorInput)
        // TextView applies the multi-line input type at the very end of its constructor, after the
        // XML attrs were read, and that forces wrapping back on - so android:scrollHorizontally
        // can never win from XML and has to be re-applied from code.
        input.setHorizontallyScrolling(true)

        findViewById<MaterialButton>(R.id.editorSaveButton).apply {
            if (readOnly) {
                // the module owns this file: it is there to read, not to write back
                isVisible = false
            } else {
                setOnClickListener { save() }
            }
        }

        load()
    }

    override fun onCreateOptionsMenu(menu: Menu): Boolean {
        // no delete for a script the module ships
        if (readOnly) return false
        menuInflater.inflate(R.menu.menu_editor, menu)
        return true
    }

    override fun onOptionsItemSelected(item: MenuItem): Boolean {
        return when (item.itemId) {
            R.id.action_revert -> {
                confirmRemove()
                true
            }

            else -> super.onOptionsItemSelected(item)
        }
    }

    private fun load() {
        lifecycleScope.launch {
            val read = withContext(Dispatchers.IO) { readFile(file) }

            if (read == null) {
                // there is no su to read the file with
                Toast.makeText(
                    this@ScriptEditorActivity,
                    EditingTheModuleScopeOrScriptsNeedsRootTheAppRunsSuAndNoSuWaf6ea16(),
                    Toast.LENGTH_SHORT
                ).show()
                finish()
                return@launch
            }

            invalidateOptionsMenu()

            if (readOnly) {
                // still scrollable and copyable, just impossible to type into
                input.keyListener = null
                input.isCursorVisible = false
                input.setTextIsSelectable(true)
            }

            input.setText(read.text)
            input.setSelection(0)
        }
    }

    private fun save() {
        val text = input.text?.toString().orEmpty()

        lifecycleScope.launch {
            val saved = withContext(Dispatchers.IO) {
                writeText(file, text)
            }

            val problem = failure(
                saved,
                EditingTheModuleScopeOrScriptsNeedsRootTheAppRunsSuAndNoSuWaf6ea16(),
                RootAccessWasDeniedAllowRootForFkiabInYourRootManagerThenRetd6a4d0()
            )

            if (problem == null) {
                Toast.makeText(this@ScriptEditorActivity, Script_saved(), Toast.LENGTH_SHORT).show()
                finish()
            } else {
                Toast.makeText(this@ScriptEditorActivity, CouldNotSaveTheScript(), Toast.LENGTH_SHORT).show()
            }
        }
    }

    private fun confirmRemove() {
        MaterialAlertDialogBuilder(this)
            .setTitle(Delete())
            .setMessage(AreYouSure())
            .setNegativeButton(Cancel(), null)
            .setPositiveButton(YesDeleteIt()) { _, _ -> remove() }
            .show()
    }

    private fun remove() {
        lifecycleScope.launch {
            withContext(Dispatchers.IO) { removeFile(file) }

            Toast.makeText(this@ScriptEditorActivity, UserScriptRemoved(), Toast.LENGTH_SHORT).show()
            finish()
        }
    }

    companion object {
        fun intent(context: Context, packageName: String): Intent {
            return Intent(context, ScriptEditorActivity::class.java)
                .putExtra(package_(), packageName)
        }

        /** Opens one of the module's own script files to read only: view, scroll and copy, never edit. */
        fun viewIntent(context: Context, path: String): Intent {
            return Intent(context, ScriptEditorActivity::class.java)
                .putExtra(readonly_file(), path)
        }
    }
}
