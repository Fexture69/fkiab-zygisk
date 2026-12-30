package fg

import android.content.Context
import android.content.DialogInterface
import android.content.Intent
import android.content.res.Configuration
import android.os.Bundle
import android.util.TypedValue
import android.view.LayoutInflater
import android.view.Menu
import android.view.MenuItem
import android.view.View
import android.widget.EditText
import android.widget.LinearLayout
import android.widget.TextView
import android.widget.Toast
import androidx.activity.OnBackPressedCallback
import androidx.activity.result.contract.ActivityResultContracts
import androidx.appcompat.app.AppCompatActivity
import androidx.core.content.ContextCompat
import androidx.core.view.ViewCompat
import androidx.core.view.WindowCompat
import androidx.core.view.WindowInsetsCompat
import androidx.core.view.isVisible
import androidx.core.widget.doAfterTextChanged
import androidx.lifecycle.lifecycleScope
import com.fkiab.zygisk.Cancel
import com.fkiab.zygisk.EditingTheModuleScopeOrScriptsNeedsRootTheAppRunsSuAndNoSuWaf6ea16
import com.fkiab.zygisk.R
import com.fkiab.zygisk.RootAccessWasDeniedAllowRootForFkiabInYourRootManagerThenRetd6a4d0
import com.fkiab.zygisk.UserScriptRemoved
import com.fkiab.zygisk.global
import com.fkiab.zygisk.package_
import com.fkiab.zygisk.readonly_file
import com.fkiab.zygisk.user
import com.google.android.material.appbar.MaterialToolbar
import com.google.android.material.bottomsheet.BottomSheetBehavior
import com.google.android.material.bottomsheet.BottomSheetDialog
import com.google.android.material.button.MaterialButton
import com.google.android.material.dialog.MaterialAlertDialogBuilder
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext

/**
 * Focused JavaScript Editor workspace: no bottom nav or global module header, explicit document
 * state machine (Clean / Modified / Saving / Saved / Bundled Read-only), Undo/Redo, inline Find,
 * Snippets bottom sheet, live `Ln, Col` cursor status, and unsaved-changes / delete guards.
 */
class ScriptEditorActivity : AppCompatActivity() {

    private data class EditSnapshot(val text: String, val selection: Int)

    private data class Snippet(
        val title: String,
        val code: String,
        val cursorFromEnd: Int,
    )

    private lateinit var toolbar: MaterialToolbar
    private lateinit var input: CodeEditText
    private lateinit var saveButton: MaterialButton
    private lateinit var undoButton: MaterialButton
    private lateinit var redoButton: MaterialButton
    private lateinit var findButton: MaterialButton
    private lateinit var snippetsButton: MaterialButton
    private lateinit var saveCopyBarButton: MaterialButton
    private lateinit var findBar: View
    private lateinit var findInput: EditText
    private lateinit var findCount: TextView
    private lateinit var cursorPosView: TextView
    private lateinit var encodingView: TextView

    private var snippetsSheet: BottomSheetDialog? = null

    private var isLoaded: Boolean = false
    private var isSaving: Boolean = false
    private var showSavedTransient: Boolean = false
    private var loadedText: String = ""
    private var packageNameArg: String = ""
    private var viewFile: String? = null
    private var file: String = ""

    private val readOnly: Boolean get() = viewFile != null
    private val isDirty: Boolean
        get() = !readOnly && isLoaded && input.text?.toString().orEmpty() != loadedText

    private val undoStack = ArrayDeque<EditSnapshot>()
    private val redoStack = ArrayDeque<EditSnapshot>()
    private var lastTrackedText: String = ""
    private var lastTrackedSelection: Int = 0
    private var suppressHistory = false

    private var findMatches: List<IntRange> = emptyList()
    private var currentMatchIndex: Int = -1
    private var codeTextSizeSp: Float = DEFAULT_CODE_SP

    private val exportLauncher =
        registerForActivityResult(ActivityResultContracts.CreateDocument("application/javascript")) { uri ->
            if (uri == null) return@registerForActivityResult
            val text = input.text?.toString().orEmpty()
            lifecycleScope.launch {
                val ok = withContext(Dispatchers.IO) {
                    try {
                        contentResolver.openOutputStream(uri)?.use { stream ->
                            stream.write(text.toByteArray(Charsets.UTF_8))
                        }
                        true
                    } catch (_: Exception) {
                        false
                    }
                }
                Toast.makeText(
                    this@ScriptEditorActivity,
                    if (ok) R.string.fk_script_exported else R.string.fk_script_export_failed,
                    Toast.LENGTH_SHORT
                ).show()
            }
        }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        WindowCompat.setDecorFitsSystemWindows(window, false)
        setContentView(R.layout.activity_editor)

        val root = findViewById<View>(R.id.editorRoot)
        val isNight = (resources.configuration.uiMode and Configuration.UI_MODE_NIGHT_MASK) ==
            Configuration.UI_MODE_NIGHT_YES
        WindowCompat.getInsetsController(window, root).apply {
            isAppearanceLightStatusBars = !isNight
            isAppearanceLightNavigationBars = !isNight
        }
        ViewCompat.setOnApplyWindowInsetsListener(root) { view, insets ->
            val bars = insets.getInsets(WindowInsetsCompat.Type.systemBars() or WindowInsetsCompat.Type.ime())
            view.setPadding(bars.left, bars.top, bars.right, bars.bottom)
            insets
        }

        viewFile = intent.getStringExtra(readonly_file())
        packageNameArg = intent.getStringExtra(package_()) ?: ""
        file = viewFile ?: scriptFile(user(), packageNameArg)

        toolbar = findViewById(R.id.editorToolbar)
        setSupportActionBar(toolbar)
        supportActionBar?.title = displayTitle()
        toolbar.setNavigationOnClickListener { attemptClose() }

        onBackPressedDispatcher.addCallback(this, object : OnBackPressedCallback(true) {
            override fun handleOnBackPressed() {
                if (findBar.isVisible) {
                    closeFindBar()
                } else {
                    attemptClose()
                }
            }
        })

        saveButton = findViewById(R.id.editorSaveButton)
        undoButton = findViewById(R.id.editorUndo)
        redoButton = findViewById(R.id.editorRedo)
        findButton = findViewById(R.id.editorFind)
        snippetsButton = findViewById(R.id.editorSnippets)
        saveCopyBarButton = findViewById(R.id.editorSaveCopyBar)
        findBar = findViewById(R.id.editorFindBar)
        findInput = findViewById(R.id.editorFindInput)
        findCount = findViewById(R.id.editorFindCount)
        cursorPosView = findViewById(R.id.editorCursorPos)
        encodingView = findViewById(R.id.editorEncoding)

        input = findViewById(R.id.editorInput)
        input.setHorizontallyScrolling(true)

        codeTextSizeSp = getSharedPreferences(PREFS_NAME, Context.MODE_PRIVATE)
            .getFloat(KEY_CODE_SP, DEFAULT_CODE_SP)
            .coerceIn(MIN_CODE_SP, MAX_CODE_SP)
        applyCodeTextSize()

        encodingView.text = if (readOnly) {
            "${getString(R.string.fk_editor_encoding)} · ${getString(R.string.fk_editor_readonly)}"
        } else {
            "${getString(R.string.fk_editor_encoding)} · ${getString(R.string.fk_scripts_user_label)}"
        }

        if (readOnly) {
            saveButton.isVisible = false
            undoButton.isVisible = false
            redoButton.isVisible = false
            snippetsButton.isVisible = false
            saveCopyBarButton.isVisible = true
            saveCopyBarButton.setOnClickListener { saveCopyToUserScript() }
        } else {
            saveButton.isVisible = true
            saveButton.isEnabled = false
            saveButton.setOnClickListener { save(closeAfter = false) }

            undoButton.setOnClickListener { performUndo() }
            redoButton.setOnClickListener { performRedo() }
            snippetsButton.setOnClickListener { showSnippetsSheet() }
        }

        findButton.setOnClickListener {
            if (findBar.isVisible) closeFindBar() else openFindBar()
        }
        findViewById<View>(R.id.editorFindClose).setOnClickListener { closeFindBar() }
        findViewById<View>(R.id.editorFindNext).setOnClickListener { stepFindMatch(+1) }
        findViewById<View>(R.id.editorFindPrev).setOnClickListener { stepFindMatch(-1) }
        findInput.doAfterTextChanged {
            recomputeFindMatches(jumpToFirst = true)
        }

        input.onSelectionChangedListener = { selStart, _ ->
            updateCursorPosition(selStart)
        }

        input.doAfterTextChanged { editable ->
            val currentText = editable?.toString().orEmpty()
            val sel = input.selectionStart.coerceAtLeast(0)
            if (isLoaded && !readOnly && !suppressHistory && currentText != lastTrackedText) {
                undoStack.addLast(EditSnapshot(lastTrackedText, lastTrackedSelection))
                while (undoStack.size > MAX_HISTORY) {
                    undoStack.removeFirst()
                }
                redoStack.clear()
                lastTrackedText = currentText
                lastTrackedSelection = sel
                showSavedTransient = false
            }
            updateCursorPosition(sel)
            updateDocumentStateUi()
            if (findBar.isVisible) {
                recomputeFindMatches(jumpToFirst = false)
            }
        }

        input.isEnabled = false
        updateCursorPosition(0)
        updateDocumentStateUi()

        load()
    }

    override fun onDestroy() {
        snippetsSheet?.dismiss()
        snippetsSheet = null
        super.onDestroy()
    }

    override fun onCreateOptionsMenu(menu: Menu): Boolean {
        if (!isLoaded) return false
        menuInflater.inflate(R.menu.menu_editor, menu)
        return true
    }

    override fun onPrepareOptionsMenu(menu: Menu): Boolean {
        menu.findItem(R.id.action_revert)?.isVisible = !readOnly && isLoaded
        menu.findItem(R.id.action_save_copy)?.apply {
            isVisible = isLoaded && packageNameArg.isNotEmpty()
            title = getString(if (readOnly) R.string.fk_script_save_copy else R.string.fk_script_duplicate)
        }
        menu.findItem(R.id.action_export_script)?.isVisible = isLoaded
        return super.onPrepareOptionsMenu(menu)
    }

    override fun onOptionsItemSelected(item: MenuItem): Boolean {
        return when (item.itemId) {
            R.id.action_revert -> {
                confirmRemove()
                true
            }

            R.id.action_save_copy -> {
                saveCopyToUserScript()
                true
            }

            R.id.action_export_script -> {
                val baseName = packageNameArg.ifBlank { file.substringAfterLast('/').removeSuffix(".js") }
                exportLauncher.launch("$baseName.js")
                true
            }

            R.id.action_code_larger -> {
                adjustCodeTextSize(+1.5f)
                true
            }

            R.id.action_code_smaller -> {
                adjustCodeTextSize(-1.5f)
                true
            }

            else -> super.onOptionsItemSelected(item)
        }
    }

    private fun displayTitle(): String = when {
        packageNameArg.isNotEmpty() && packageNameArg == global() -> global()
        packageNameArg.isNotEmpty() -> scriptLabel(this, packageNameArg)
        readOnly -> file.substringAfterLast('/')
        else -> getString(R.string.fk_scripts_title)
    }

    private fun applyCodeTextSize() {
        input.setTextSize(TypedValue.COMPLEX_UNIT_SP, codeTextSizeSp)
    }

    private fun adjustCodeTextSize(delta: Float) {
        codeTextSizeSp = (codeTextSizeSp + delta).coerceIn(MIN_CODE_SP, MAX_CODE_SP)
        getSharedPreferences(PREFS_NAME, Context.MODE_PRIVATE)
            .edit()
            .putFloat(KEY_CODE_SP, codeTextSizeSp)
            .apply()
        applyCodeTextSize()
    }

    private fun updateCursorPosition(offset: Int) {
        val text = input.text?.toString().orEmpty()
        val clamped = offset.coerceIn(0, text.length)
        var line = 1
        var lastNl = -1
        for (i in 0 until clamped) {
            if (text[i] == '\n') {
                line++
                lastNl = i
            }
        }
        val col = clamped - lastNl
        cursorPosView.text = getString(R.string.fk_editor_cursor_pos, line, col)
    }

    private fun updateDocumentStateUi() {
        undoButton.isEnabled = isLoaded && !readOnly && undoStack.isNotEmpty() && !isSaving
        redoButton.isEnabled = isLoaded && !readOnly && redoStack.isNotEmpty() && !isSaving
        snippetsButton.isEnabled = isLoaded && !readOnly && !isSaving
        findButton.isEnabled = isLoaded

        when {
            readOnly -> {
                supportActionBar?.subtitle = getString(R.string.fk_editor_readonly)
                saveButton.isVisible = false
            }

            isSaving -> {
                supportActionBar?.subtitle = getString(R.string.fk_editor_saving)
                saveButton.isEnabled = false
            }

            isDirty -> {
                supportActionBar?.subtitle = getString(R.string.fk_editor_unsaved)
                saveButton.isEnabled = true
            }

            showSavedTransient -> {
                supportActionBar?.subtitle = getString(R.string.fk_editor_saved)
                saveButton.isEnabled = false
            }

            else -> {
                supportActionBar?.subtitle = packageNameArg.ifBlank { null }
                saveButton.isEnabled = false
            }
        }
    }

    private fun performUndo() {
        val snap = undoStack.removeLastOrNull() ?: return
        val currentText = input.text?.toString().orEmpty()
        val currentSel = input.selectionStart.coerceAtLeast(0)
        redoStack.addLast(EditSnapshot(currentText, currentSel))
        applySnapshot(snap)
    }

    private fun performRedo() {
        val snap = redoStack.removeLastOrNull() ?: return
        val currentText = input.text?.toString().orEmpty()
        val currentSel = input.selectionStart.coerceAtLeast(0)
        undoStack.addLast(EditSnapshot(currentText, currentSel))
        applySnapshot(snap)
    }

    private fun applySnapshot(snap: EditSnapshot) {
        suppressHistory = true
        try {
            input.setText(snap.text)
            val pos = snap.selection.coerceIn(0, snap.text.length)
            input.setSelection(pos)
            lastTrackedText = snap.text
            lastTrackedSelection = pos
        } finally {
            suppressHistory = false
        }
        updateCursorPosition(snap.selection)
        updateDocumentStateUi()
    }

    private fun openFindBar() {
        findBar.isVisible = true
        findInput.requestFocus()
        recomputeFindMatches(jumpToFirst = true)
    }

    private fun closeFindBar() {
        findBar.isVisible = false
        findMatches = emptyList()
        currentMatchIndex = -1
        findCount.text = ""
    }

    private fun recomputeFindMatches(jumpToFirst: Boolean) {
        val needle = findInput.text?.toString().orEmpty()
        val haystack = input.text?.toString().orEmpty()
        if (needle.isEmpty() || haystack.isEmpty()) {
            findMatches = emptyList()
            currentMatchIndex = -1
            findCount.text = ""
            return
        }

        val matches = ArrayList<IntRange>()
        var idx = haystack.indexOf(needle, 0, ignoreCase = true)
        while (idx >= 0) {
            matches.add(idx until (idx + needle.length))
            idx = haystack.indexOf(needle, idx + needle.length, ignoreCase = true)
        }
        findMatches = matches
        if (matches.isEmpty()) {
            currentMatchIndex = -1
            findCount.text = getString(R.string.fk_editor_no_matches)
        } else {
            currentMatchIndex = if (jumpToFirst || currentMatchIndex !in matches.indices) 0 else currentMatchIndex
            highlightCurrentMatch(focusEditor = false)
        }
    }

    private fun stepFindMatch(delta: Int) {
        if (findMatches.isEmpty()) return
        currentMatchIndex = (currentMatchIndex + delta + findMatches.size) % findMatches.size
        highlightCurrentMatch(focusEditor = true)
    }

    private fun highlightCurrentMatch(focusEditor: Boolean) {
        val range = findMatches.getOrNull(currentMatchIndex) ?: return
        findCount.text = getString(R.string.fk_editor_match_pos, currentMatchIndex + 1, findMatches.size)
        if (focusEditor) {
            input.requestFocus()
        }
        val maxLen = input.text?.length ?: 0
        val start = range.first.coerceIn(0, maxLen)
        val end = (range.last + 1).coerceIn(start, maxLen)
        input.setSelection(start, end)
    }

    private fun showSnippetsSheet() {
        if (!isLoaded || readOnly) return
        val view = layoutInflater.inflate(R.layout.sheet_snippets, null)
        val dialog = BottomSheetDialog(this)
        dialog.setContentView(view)
        dialog.behavior.skipCollapsed = true
        dialog.behavior.state = BottomSheetBehavior.STATE_EXPANDED
        snippetsSheet = dialog

        val titleView = view.findViewById<TextView>(R.id.snippetsTitle)
        ViewCompat.setAccessibilityHeading(titleView, true)

        val container = view.findViewById<LinearLayout>(R.id.snippetsContainer)
        val inflater = LayoutInflater.from(this)
        for (snippet in SNIPPETS) {
            val row = LinearLayout(this).apply {
                orientation = LinearLayout.VERTICAL
                background = ContextCompat.getDrawable(this@ScriptEditorActivity, R.drawable.fk_row_background)
                isClickable = true
                isFocusable = true
                minimumHeight = dp(56)
                setPadding(dp(12), dp(10), dp(12), dp(10))
            }
            val title = TextView(this).apply {
                text = snippet.title
                setTextAppearance(R.style.TextAppearance_FKZG_Row)
            }
            val preview = TextView(this).apply {
                text = snippet.code.replace("\n", " ")
                setTextAppearance(R.style.TextAppearance_FKZG_Meta)
                typeface = android.graphics.Typeface.MONOSPACE
            }
            row.addView(title)
            row.addView(preview)
            row.setOnClickListener {
                insertSnippet(snippet.code, snippet.cursorFromEnd)
                dialog.dismiss()
            }
            container.addView(row)

            val divider = View(this).apply {
                layoutParams = LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, dp(1))
                setBackgroundColor(ContextCompat.getColor(this@ScriptEditorActivity, R.color.stroke))
                importantForAccessibility = View.IMPORTANT_FOR_ACCESSIBILITY_NO
            }
            container.addView(divider)
        }
        // Keep inflater reference used cleanly if extended later
        inflater.context

        dialog.show()
    }

    private fun dp(value: Int): Int =
        TypedValue.applyDimension(TypedValue.COMPLEX_UNIT_DIP, value.toFloat(), resources.displayMetrics).toInt()

    private fun insertSnippet(snippet: String, cursorFromEnd: Int) {
        if (!isLoaded || readOnly) return
        if (!input.hasFocus()) {
            input.requestFocus()
        }
        val editable = input.text ?: return
        val start = maxOf(input.selectionStart, 0)
        val end = maxOf(input.selectionEnd, 0)
        val min = minOf(start, end)
        val max = maxOf(start, end)
        editable.replace(min, max, snippet)
        val cursor = (min + snippet.length - cursorFromEnd).coerceIn(0, editable.length)
        input.setSelection(cursor)
    }

    private fun load() {
        lifecycleScope.launch {
            val read = withContext(Dispatchers.IO) { readFile(file) }
            if (read == null) {
                Toast.makeText(
                    this@ScriptEditorActivity,
                    EditingTheModuleScopeOrScriptsNeedsRootTheAppRunsSuAndNoSuWaf6ea16(),
                    Toast.LENGTH_SHORT
                ).show()
                finish()
                return@launch
            }

            loadedText = read.text
            lastTrackedText = read.text
            lastTrackedSelection = 0
            undoStack.clear()
            redoStack.clear()
            isLoaded = true
            invalidateOptionsMenu()

            suppressHistory = true
            try {
                input.isEnabled = true
                if (readOnly) {
                    input.keyListener = null
                    input.isCursorVisible = false
                    input.setTextIsSelectable(true)
                }
                input.setText(read.text)
                input.setSelection(0)
            } finally {
                suppressHistory = false
            }
            updateCursorPosition(0)
            updateDocumentStateUi()
        }
    }

    private fun save(closeAfter: Boolean) {
        if (!isLoaded || readOnly || isSaving) return
        val text = input.text?.toString().orEmpty()
        isSaving = true
        updateDocumentStateUi()

        lifecycleScope.launch {
            val saved = withContext(Dispatchers.IO) {
                writeText(file, text)
            }
            val problem = failure(
                saved,
                EditingTheModuleScopeOrScriptsNeedsRootTheAppRunsSuAndNoSuWaf6ea16(),
                RootAccessWasDeniedAllowRootForFkiabInYourRootManagerThenRetd6a4d0(),
            )
            isSaving = false
            if (problem == null) {
                loadedText = text
                showSavedTransient = true
                updateDocumentStateUi()
                Toast.makeText(this@ScriptEditorActivity, R.string.fk_editor_saved, Toast.LENGTH_SHORT).show()
                if (closeAfter) {
                    finish()
                }
            } else {
                updateDocumentStateUi()
                Toast.makeText(this@ScriptEditorActivity, R.string.fk_editor_save_failed, Toast.LENGTH_LONG).show()
            }
        }
    }

    private fun saveCopyToUserScript() {
        val targetPkg = packageNameArg.ifBlank {
            file.substringAfterLast('/').removeSuffix(".js")
        }
        if (targetPkg.isBlank()) return
        val content = input.text?.toString().orEmpty()
        lifecycleScope.launch {
            val targetPath = scriptFile(user(), targetPkg)
            val saved = withContext(Dispatchers.IO) { writeText(targetPath, content) }
            val problem = failure(
                saved,
                EditingTheModuleScopeOrScriptsNeedsRootTheAppRunsSuAndNoSuWaf6ea16(),
                RootAccessWasDeniedAllowRootForFkiabInYourRootManagerThenRetd6a4d0(),
            )
            if (problem == null) {
                Toast.makeText(this@ScriptEditorActivity, R.string.fk_script_copied_as_user, Toast.LENGTH_SHORT).show()
                if (readOnly) {
                    startActivity(intent(this@ScriptEditorActivity, targetPkg))
                    finish()
                }
            } else {
                Toast.makeText(this@ScriptEditorActivity, problem, Toast.LENGTH_SHORT).show()
            }
        }
    }

    private fun attemptClose() {
        if (!isDirty) {
            finish()
            return
        }
        val dialog = MaterialAlertDialogBuilder(this)
            .setTitle(R.string.fk_editor_leave_title)
            .setMessage(R.string.fk_editor_leave_message)
            .setPositiveButton(R.string.fk_editor_save) { _, _ -> save(closeAfter = true) }
            .setNeutralButton(R.string.fk_editor_keep_editing, null)
            .setNegativeButton(R.string.fk_editor_discard) { _, _ -> finish() }
            .create()
        dialog.setOnShowListener {
            dialog.getButton(DialogInterface.BUTTON_NEUTRAL)?.requestFocus()
        }
        dialog.show()
    }

    private fun confirmRemove() {
        val label = displayTitle()
        val dialog = MaterialAlertDialogBuilder(this)
            .setTitle(R.string.fk_script_delete_title)
            .setMessage(getString(R.string.fk_script_delete_message, label))
            .setNegativeButton(Cancel(), null)
            .setPositiveButton(R.string.fk_script_delete, null)
            .create()

        dialog.setOnShowListener {
            // Default focus on Cancel for destructive action safety.
            dialog.getButton(DialogInterface.BUTTON_NEGATIVE)?.requestFocus()
            val deleteBtn = dialog.getButton(DialogInterface.BUTTON_POSITIVE)
            deleteBtn?.setTextColor(ContextCompat.getColor(this, R.color.error))
            deleteBtn?.setOnClickListener {
                deleteBtn.isEnabled = false
                remove(dialog, deleteBtn)
            }
        }
        dialog.show()
    }

    private fun remove(dialog: androidx.appcompat.app.AlertDialog, deleteBtn: android.widget.Button) {
        lifecycleScope.launch {
            val removed = withContext(Dispatchers.IO) {
                val res = removeFile(file)
                if (res != null && res.code == 0 && packageNameArg.isNotEmpty()) {
                    val disabled = disabledFile(user())
                    val current = names(disabled)
                    if (current != null && current.contains(packageNameArg)) {
                        writeNames(disabled, current.filterNot { it == packageNameArg })
                    }
                }
                res
            }

            val problem = failure(
                removed,
                EditingTheModuleScopeOrScriptsNeedsRootTheAppRunsSuAndNoSuWaf6ea16(),
                RootAccessWasDeniedAllowRootForFkiabInYourRootManagerThenRetd6a4d0(),
            )

            if (problem == null) {
                dialog.dismiss()
                Toast.makeText(this@ScriptEditorActivity, UserScriptRemoved(), Toast.LENGTH_SHORT).show()
                finish()
            } else {
                deleteBtn.isEnabled = true
                Toast.makeText(this@ScriptEditorActivity, problem, Toast.LENGTH_SHORT).show()
            }
        }
    }

    companion object {
        private const val PREFS_NAME = "fkzg_editor_prefs"
        private const val KEY_CODE_SP = "code_text_size_sp"
        private const val DEFAULT_CODE_SP = 14f
        private const val MIN_CODE_SP = 11f
        private const val MAX_CODE_SP = 24f
        private const val MAX_HISTORY = 100

        private val SNIPPETS = listOf(
            Snippet("Java.perform", "Java.perform(function () {\n    \n});", cursorFromEnd = 4),
            Snippet("Java.use", "Java.use(\"\")", cursorFromEnd = 2),
            Snippet(".overload", ".overload(\"\")", cursorFromEnd = 2),
            Snippet(".callOriginal()", ".callOriginal()", cursorFromEnd = 1),
            Snippet("return SKIP", "return SKIP;", cursorFromEnd = 0),
            Snippet("console.log", "console.log(\"\");", cursorFromEnd = 3),
        )

        fun intent(context: Context, packageName: String): Intent {
            return Intent(context, ScriptEditorActivity::class.java)
                .putExtra(package_(), packageName)
        }

        /** Opens one of the module's bundled scripts read-only: inspect, find, copy, or save a copy. */
        fun viewIntent(context: Context, path: String, packageName: String = ""): Intent {
            return Intent(context, ScriptEditorActivity::class.java)
                .putExtra(readonly_file(), path)
                .putExtra(package_(), packageName)
        }
    }
}
