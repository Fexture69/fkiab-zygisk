package fg

import android.app.Dialog
import android.content.Context
import android.content.DialogInterface
import android.content.Intent
import android.net.Uri
import android.os.Bundle
import android.view.LayoutInflater
import android.view.MotionEvent
import android.view.View
import android.view.ViewGroup
import android.view.inputmethod.InputMethodManager
import android.widget.Button
import android.widget.ImageView
import android.widget.PopupMenu
import android.widget.ProgressBar
import android.widget.TextView
import android.widget.Toast
import androidx.activity.OnBackPressedCallback
import androidx.activity.result.contract.ActivityResultContracts
import androidx.core.content.ContextCompat
import androidx.core.view.AccessibilityDelegateCompat
import androidx.core.view.ViewCompat
import androidx.core.view.accessibility.AccessibilityNodeInfoCompat
import androidx.core.view.isVisible
import androidx.core.widget.doAfterTextChanged
import androidx.fragment.app.Fragment
import androidx.fragment.app.activityViewModels
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.lifecycleScope
import androidx.lifecycle.repeatOnLifecycle
import androidx.recyclerview.widget.DiffUtil
import androidx.recyclerview.widget.LinearLayoutManager
import androidx.recyclerview.widget.ListAdapter
import androidx.recyclerview.widget.RecyclerView
import com.fkiab.zygisk.*
import com.fkiab.zygisk.Cancel
import com.fkiab.zygisk.NewScript
import com.fkiab.zygisk.R
import com.fkiab.zygisk.UserScriptRemoved
import com.fkiab.zygisk.bundled
import com.fkiab.zygisk.customScriptRunningOnEveryApp
import com.fkiab.zygisk.global
import com.fkiab.zygisk.globalJs
import com.fkiab.zygisk.user
import com.fkiab.zygisk.userScriptJs
import com.fkiab.zygisk.user_script
import com.google.android.material.bottomsheet.BottomSheetBehavior
import com.google.android.material.bottomsheet.BottomSheetDialog
import com.google.android.material.button.MaterialButton
import com.google.android.material.dialog.MaterialAlertDialogBuilder
import com.google.android.material.materialswitch.MaterialSwitch
import com.google.android.material.textfield.TextInputEditText
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext

/**
 * Scripts — Script library environment: ownership-grouped flat list (User scripts / Bundled
 * scripts), expandable on-demand search, compact New action (create or import), explicit
 * committed switch states, and scrollable Script details bottom sheet.
 */
class ScriptsFragment : Fragment() {

    private val viewModel: MainViewModel by activityViewModels()
    private lateinit var adapter: GroupedScriptAdapter
    private lateinit var list: RecyclerView
    private lateinit var searchLayout: View
    private lateinit var search: TextInputEditText
    private lateinit var summary: TextView
    private lateinit var emptyContainer: View
    private lateinit var loadingSpinner: ProgressBar
    private lateinit var emptyIcon: ImageView
    private lateinit var emptyTitle: TextView
    private lateinit var emptyMessage: TextView
    private lateinit var emptyAction: MaterialButton

    private var pickerDialog: Dialog? = null
    private var sheet: BottomSheetDialog? = null

    private var query: String = ""
    private var searchExpanded = false
    private var currentState: UiState = UiState()
    private var pendingExportScript: ScriptRow? = null

    private val importLauncher =
        registerForActivityResult(ActivityResultContracts.OpenDocument()) { uri ->
            if (uri == null) return@registerForActivityResult
            viewLifecycleOwner.lifecycleScope.launch {
                val content = withContext(Dispatchers.IO) {
                    try {
                        requireContext().contentResolver.openInputStream(uri)
                            ?.bufferedReader(Charsets.UTF_8)
                            ?.use { it.readText() }
                    } catch (_: Exception) {
                        null
                    }
                }
                if (content == null) {
                    Toast.makeText(requireContext(), R.string.fk_scripts_import_failed, Toast.LENGTH_SHORT).show()
                    return@launch
                }
                pickPackage(title = getString(R.string.fk_scripts_import)) { targetPkg ->
                    viewLifecycleOwner.lifecycleScope.launch {
                        val problem = viewModel.writeUserScript(targetPkg, content)
                        if (problem == null) {
                            viewModel.refresh()
                            openEditor(targetPkg)
                        } else {
                            Toast.makeText(requireContext(), problem, Toast.LENGTH_SHORT).show()
                        }
                    }
                }
            }
        }

    private val exportLauncher =
        registerForActivityResult(ActivityResultContracts.CreateDocument("application/javascript")) { uri ->
            val script = pendingExportScript
            pendingExportScript = null
            if (uri == null || script == null) return@registerForActivityResult
            viewLifecycleOwner.lifecycleScope.launch {
                val ok = withContext(Dispatchers.IO) {
                    val read = readFile(scriptFile(script.kind, script.packageName)) ?: return@withContext false
                    try {
                        requireContext().contentResolver.openOutputStream(uri)?.use { stream ->
                            stream.write(read.text.toByteArray(Charsets.UTF_8))
                        }
                        true
                    } catch (_: Exception) {
                        false
                    }
                }
                Toast.makeText(
                    requireContext(),
                    if (ok) R.string.fk_script_exported else R.string.fk_script_export_failed,
                    Toast.LENGTH_SHORT
                ).show()
            }
        }

    override fun onCreateView(
        inflater: LayoutInflater,
        container: ViewGroup?,
        savedInstanceState: Bundle?,
    ): View {
        val v = inflater.inflate(R.layout.page_scripts, container, false)

        val heading = v.findViewById<TextView>(R.id.scriptsHeading)
        ViewCompat.setAccessibilityHeading(heading, true)

        summary = v.findViewById(R.id.scriptsSummary)
        searchLayout = v.findViewById(R.id.searchLayout)
        search = v.findViewById(R.id.searchInput)
        list = v.findViewById(R.id.scriptsList)
        emptyContainer = v.findViewById(R.id.scriptsEmptyContainer)
        loadingSpinner = v.findViewById(R.id.scriptsLoadingSpinner)
        emptyIcon = v.findViewById(R.id.scriptsEmptyIcon)
        emptyTitle = v.findViewById(R.id.scriptsEmptyTitle)
        emptyMessage = v.findViewById(R.id.scriptsEmptyMessage)
        emptyAction = v.findViewById(R.id.scriptsEmptyAction)

        val searchToggle = v.findViewById<MaterialButton>(R.id.scriptsSearchToggle)
        val newButton = v.findViewById<MaterialButton>(R.id.newScriptButton)

        adapter = GroupedScriptAdapter(
            context = requireContext(),
            onPrimaryClick = { script ->
                if (script.kind == user()) {
                    openEditor(script.packageName)
                } else {
                    showDetails(script)
                }
            },
            onDetailsClick = { script -> showDetails(script) },
            onToggleChanged = { script, requested -> viewModel.setScriptEnabled(script, requested) },
        )

        list.layoutManager = LinearLayoutManager(requireContext())
        list.adapter = adapter
        list.itemAnimator = null

        val backFromSearch = object : OnBackPressedCallback(false) {
            override fun handleOnBackPressed() {
                setSearchExpanded(false)
            }
        }
        requireActivity().onBackPressedDispatcher.addCallback(viewLifecycleOwner, backFromSearch)

        searchToggle.setOnClickListener {
            setSearchExpanded(!searchExpanded)
            backFromSearch.isEnabled = searchExpanded
        }

        newButton.setOnClickListener { anchor ->
            showNewScriptMenu(anchor)
        }

        search.doAfterTextChanged {
            query = it?.toString().orEmpty()
            renderScripts()
        }

        list.addOnItemTouchListener(object : RecyclerView.SimpleOnItemTouchListener() {
            override fun onInterceptTouchEvent(rv: RecyclerView, e: MotionEvent): Boolean {
                if (e.actionMasked == MotionEvent.ACTION_DOWN) hideKeyboard()
                return false
            }
        })

        viewLifecycleOwner.lifecycleScope.launch {
            repeatOnLifecycle(Lifecycle.State.STARTED) {
                launch {
                    viewModel.state.collect { state ->
                        currentState = state
                        renderScripts()
                    }
                }
                launch {
                    viewModel.rootProblem.collect { problem ->
                        Toast.makeText(requireContext(), problem, Toast.LENGTH_SHORT).show()
                    }
                }
            }
        }

        return v
    }

    override fun onResume() {
        super.onResume()
        viewModel.refresh()
    }

    override fun onDestroyView() {
        pickerDialog?.dismiss()
        pickerDialog = null
        sheet?.dismiss()
        sheet = null
        super.onDestroyView()
    }

    private fun setSearchExpanded(expanded: Boolean) {
        searchExpanded = expanded
        searchLayout.isVisible = expanded
        if (expanded) {
            search.requestFocus()
            requireContext().getSystemService(InputMethodManager::class.java)
                ?.showSoftInput(search, 0)
        } else {
            search.setText("")
            hideKeyboard()
            search.clearFocus()
        }
    }

    private fun hideKeyboard() {
        if (!search.hasFocus()) return
        requireContext().getSystemService(InputMethodManager::class.java)
            ?.hideSoftInputFromWindow(search.windowToken, 0)
    }

    private fun showNewScriptMenu(anchor: View) {
        val popup = PopupMenu(requireContext(), anchor)
        popup.menu.add(0, MENU_CREATE, 0, R.string.fk_scripts_create)
        popup.menu.add(0, MENU_IMPORT, 1, R.string.fk_scripts_import)
        popup.setOnMenuItemClickListener { item ->
            when (item.itemId) {
                MENU_CREATE -> {
                    pickPackage(title = NewScript()) { pkg -> openEditor(pkg) }
                    true
                }

                MENU_IMPORT -> {
                    importLauncher.launch(arrayOf("application/javascript", "text/javascript", "text/plain", "*/*"))
                    true
                }

                else -> false
            }
        }
        popup.show()
    }

    private fun renderScripts() {
        val state = currentState
        val all = state.scripts
        val enabledCount = all.count { it.enabled }

        if (all.isNotEmpty()) {
            summary.isVisible = true
            summary.text = getString(R.string.fk_scripts_enabled_summary, enabledCount, all.size)
        } else {
            summary.isVisible = false
        }

        if (state.isLoading && all.isEmpty()) {
            list.isVisible = false
            emptyContainer.isVisible = true
            loadingSpinner.isVisible = true
            emptyIcon.isVisible = false
            emptyTitle.text = getString(R.string.fk_scripts_loading)
            emptyMessage.text = ""
            emptyAction.isVisible = false
            return
        }

        val rootBlocked = state.rootNeeded ||
            state.rootStatus == RootStatus.DENIED ||
            state.rootStatus == RootStatus.MISSING_SU

        if (all.isEmpty()) {
            list.isVisible = false
            emptyContainer.isVisible = true
            loadingSpinner.isVisible = false
            emptyIcon.isVisible = true

            if (rootBlocked) {
                emptyTitle.text = getString(R.string.fk_root_required)
                emptyMessage.text = getString(R.string.fk_scripts_root_denied)
                emptyAction.isVisible = false
            } else {
                emptyTitle.text = getString(R.string.fk_scripts_empty_title)
                emptyMessage.text = getString(R.string.fk_scripts_empty_hint)
                emptyAction.isVisible = true
                emptyAction.text = getString(R.string.fk_scripts_create)
                emptyAction.setOnClickListener {
                    pickPackage(title = NewScript()) { pkg -> openEditor(pkg) }
                }
            }
            return
        }

        val needle = query.trim()
        val matching = all.filter { script ->
            val label = scriptLabel(requireContext(), script.packageName)
            needle.isEmpty() ||
                script.packageName.contains(needle, ignoreCase = true) ||
                label.contains(needle, ignoreCase = true)
        }

        if (matching.isEmpty()) {
            list.isVisible = false
            emptyContainer.isVisible = true
            loadingSpinner.isVisible = false
            emptyIcon.isVisible = true
            emptyTitle.text = getString(R.string.fk_scripts_no_matches_title)
            emptyMessage.text = getString(R.string.fk_scripts_no_matches_hint)
            emptyAction.isVisible = true
            emptyAction.text = getString(R.string.fk_clear_search)
            emptyAction.setOnClickListener { setSearchExpanded(false) }
            return
        }

        val userScripts = matching.filter { it.kind == user() }
        val bundledScripts = matching.filter { it.kind != user() }

        val items = ArrayList<ScriptListItem>(matching.size + 3)

        if (needle.isEmpty() || userScripts.isNotEmpty()) {
            items.add(ScriptListItem.Header("user", getString(R.string.fk_scripts_section_user)))
            if (userScripts.isEmpty()) {
                items.add(ScriptListItem.Hint("user_hint", getString(R.string.fk_scripts_no_user)))
            } else {
                userScripts.forEach { script ->
                    val toggleState = state.scriptToggleStates[script.scriptKey()]
                        ?: ScriptToggleState.Ready(script.enabled)
                    items.add(ScriptListItem.Row(script, toggleState))
                }
            }
        }

        if (bundledScripts.isNotEmpty()) {
            items.add(ScriptListItem.Header("bundled", getString(R.string.fk_scripts_section_bundled)))
            bundledScripts.forEach { script ->
                val toggleState = state.scriptToggleStates[script.scriptKey()]
                    ?: ScriptToggleState.Ready(script.enabled)
                items.add(ScriptListItem.Row(script, toggleState))
            }
        }

        list.isVisible = true
        emptyContainer.isVisible = false
        adapter.submitList(items)
    }

    private fun openEditor(packageName: String) {
        startActivity(ScriptEditorActivity.intent(requireContext(), packageName))
    }

    private fun openReadOnlyViewer(script: ScriptRow) {
        val path = scriptFile(script.kind, script.packageName)
        startActivity(ScriptEditorActivity.viewIntent(requireContext(), path, script.packageName))
    }

    private fun showDetails(script: ScriptRow) {
        val context = requireContext()
        val view = layoutInflater.inflate(R.layout.sheet_script_details, null)
        val dialog = BottomSheetDialog(context)
        dialog.setContentView(view)
        dialog.behavior.skipCollapsed = true
        dialog.behavior.state = BottomSheetBehavior.STATE_EXPANDED
        sheet = dialog

        val isUser = script.kind == user()
        val label = scriptLabel(context, script.packageName)
        val rootBlocked = currentState.rootStatus == RootStatus.DENIED ||
            currentState.rootStatus == RootStatus.MISSING_SU

        view.findViewById<ImageView>(R.id.detailIcon).setImageDrawable(
            appIcon(context, script.packageName) ?: ContextCompat.getDrawable(context, R.drawable.ic_description)
        )
        val titleView = view.findViewById<TextView>(R.id.detailLabel)
        titleView.text = label
        ViewCompat.setAccessibilityHeading(titleView, true)

        val originMeta = if (isUser) {
            "${getString(R.string.fk_scripts_user_label)} · ${sizeLabel(script.size.toInt())}"
        } else {
            "${getString(R.string.fk_scripts_bundled_readonly)} · ${sizeLabel(script.size.toInt())}"
        }
        view.findViewById<TextView>(R.id.meta).text = originMeta

        view.findViewById<TextView>(R.id.detailStatus).text = getString(
            if (script.enabled) R.string.fk_script_enabled else R.string.fk_script_disabled
        )
        view.findViewById<TextView>(R.id.detailPackage).text = when (script.packageName) {
            global() -> globalJs()
            user_script() -> userScriptJs()
            else -> script.packageName
        }

        val modifiedRow = view.findViewById<View>(R.id.detailModifiedRow)
        modifiedRow.isVisible = script.modifiedAt.isNotBlank()
        view.findViewById<TextView>(R.id.detailModified).text = script.modifiedAt

        val descSection = view.findViewById<View>(R.id.detailDescriptionSection)
        val descText = script.description.orEmpty().trim()
        descSection.isVisible = descText.isNotEmpty()
        view.findViewById<TextView>(R.id.detailDescription).text = descText

        val primaryBtn = view.findViewById<MaterialButton>(R.id.detailPrimaryAction)
        primaryBtn.text = getString(if (isUser) R.string.fk_script_edit else R.string.fk_script_inspect)
        primaryBtn.setOnClickListener {
            dialog.dismiss()
            if (isUser) openEditor(script.packageName) else openReadOnlyViewer(script)
        }

        val copyBtn = view.findViewById<MaterialButton>(R.id.detailCopyAction)
        copyBtn.text = getString(if (isUser) R.string.fk_script_duplicate else R.string.fk_script_save_copy)
        copyBtn.isEnabled = !rootBlocked
        copyBtn.setOnClickListener {
            dialog.dismiss()
            pickPackage(title = copyBtn.text.toString()) { targetPkg ->
                viewLifecycleOwner.lifecycleScope.launch {
                    val problem = viewModel.copyScriptToUser(script, targetPkg)
                    if (problem == null) {
                        Toast.makeText(requireContext(), R.string.fk_script_copied_as_user, Toast.LENGTH_SHORT).show()
                        viewModel.refresh()
                        openEditor(targetPkg)
                    } else {
                        Toast.makeText(requireContext(), problem, Toast.LENGTH_SHORT).show()
                    }
                }
            }
        }

        val exportBtn = view.findViewById<MaterialButton>(R.id.detailExportAction)
        exportBtn.isEnabled = !rootBlocked
        exportBtn.setOnClickListener {
            pendingExportScript = script
            exportLauncher.launch("${script.packageName}.js")
            dialog.dismiss()
        }

        val linkButton = view.findViewById<MaterialButton>(R.id.detailLink)
        val url = script.url.orEmpty()
        if (isSafeHttpUrl(url)) {
            linkButton.isVisible = true
            linkButton.text = linkLabel(url)
            linkButton.setOnClickListener {
                openLink(url)
                dialog.dismiss()
            }
        } else {
            linkButton.isVisible = false
        }

        val deleteBtn = view.findViewById<MaterialButton>(R.id.detailDeleteAction)
        deleteBtn.isVisible = isUser
        deleteBtn.isEnabled = !rootBlocked
        deleteBtn.setOnClickListener {
            confirmDeleteScript(script, label, dialog)
        }

        dialog.show()
    }

    private fun confirmDeleteScript(script: ScriptRow, label: String, parentSheet: BottomSheetDialog) {
        val alert = MaterialAlertDialogBuilder(requireContext())
            .setTitle(R.string.fk_script_delete_title)
            .setMessage(getString(R.string.fk_script_delete_message, label))
            .setNegativeButton(Cancel(), null)
            .setPositiveButton(R.string.fk_script_delete, null)
            .create()

        alert.setOnShowListener {
            // Default focus on Cancel for destructive confirmation safety.
            alert.getButton(DialogInterface.BUTTON_NEGATIVE)?.requestFocus()
            val deleteButton = alert.getButton(DialogInterface.BUTTON_POSITIVE)
            deleteButton?.setTextColor(ContextCompat.getColor(requireContext(), R.color.error))
            deleteButton?.setOnClickListener {
                deleteButton.isEnabled = false
                viewLifecycleOwner.lifecycleScope.launch {
                    val problem = viewModel.deleteUserScript(script.packageName)
                    if (problem == null) {
                        alert.dismiss()
                        parentSheet.dismiss()
                        Toast.makeText(requireContext(), UserScriptRemoved(), Toast.LENGTH_SHORT).show()
                        viewModel.refresh()
                    } else {
                        deleteButton.isEnabled = true
                        Toast.makeText(requireContext(), problem, Toast.LENGTH_SHORT).show()
                    }
                }
            }
        }
        alert.show()
    }

    private fun linkLabel(url: String): String {
        val host = safeHttpHost(url)?.removePrefix(www()) ?: return ViewAppPage()
        return when {
            host == playGoogleCom() -> ViewOnGooglePlay()
            hostMatches(host, cafebazaarIr()) -> ViewOnCafeBazaar()
            hostMatches(host, myketIr()) -> ViewOnMyket()
            hostMatches(host, galaxyStore()) -> ViewOnGalaxyStore()
            hostMatches(host, appgalleryHuaweiCom()) -> ViewOnAppgallery()
            hostMatches(host, fDroidOrg()) -> ViewOnFDroid()
            hostMatches(host, apkpureCom()) -> ViewOnApkpure()
            hostMatches(host, aptoideCom()) -> ViewOnAptoide()
            hostMatches(host, amazonCom()) -> ViewOnAmazonAppstore()
            hostMatches(host, appsAppleCom()) || hostMatches(host, itunesAppleCom()) -> ViewOnAppleAppStore()
            hostMatches(host, microsoftCom()) -> ViewOnMicrosoftStore()
            hostMatches(host, githubCom()) -> ViewOnGithub()
            hostMatches(host, gitlabCom()) -> ViewOnGitlab()
            host == tMe() -> ViewOnTelegram()
            else -> ViewAppPage()
        }
    }

    private fun openLink(url: String) {
        // safeHttpHost rejects non-http(s) schemes (intent:, file:, ...) and
        // hostless URIs, so an author-supplied `// url:` header can never start
        // an arbitrary component through ACTION_VIEW.
        val host = safeHttpHost(url)?.removePrefix(www()) ?: return
        val uri = Uri.parse(url)
        val market = when {
            host == playGoogleCom() -> com_android_vending()
            hostMatches(host, fDroidOrg()) -> orgFdroidFdroid()
            hostMatches(host, apkpureCom()) -> comApkpureAegon()
            hostMatches(host, aptoideCom()) -> cmAptoidePt()
            hostMatches(host, myketIr()) -> ir_mservices_market()
            hostMatches(host, cafebazaarIr()) -> com_farsitel_bazaar()
            else -> null
        }
        if (market != null) {
            val marketIntent = Intent(Intent.ACTION_VIEW, uri).setPackage(market)
            if (marketIntent.resolveActivity(requireContext().packageManager) != null) {
                try {
                    startActivity(marketIntent)
                    return
                } catch (_: Exception) {
                    // Fall back to browser.
                }
            }
        }
        try {
            startActivity(Intent(Intent.ACTION_VIEW, uri))
        } catch (_: Exception) {
            // No browser available.
        }
    }

    private fun pickPackage(title: String, onPicked: (String) -> Unit) {
        val view = layoutInflater.inflate(R.layout.dialog_new_script, null)
        val input = view.findViewById<TextInputEditText>(R.id.searchInput)
        val choiceList = view.findViewById<RecyclerView>(R.id.choiceList)
        val empty = view.findViewById<TextView>(R.id.choiceEmpty)

        val choices = ChoiceAdapter(requireContext()) { packageName ->
            pickerDialog?.dismiss()
            onPicked(packageName)
        }

        choiceList.layoutManager = LinearLayoutManager(requireContext())
        choiceList.adapter = choices

        pickerDialog = MaterialAlertDialogBuilder(requireContext())
            .setTitle(title)
            .setView(view)
            .setNegativeButton(Cancel(), null)
            .create()

        val appCtx = requireContext().applicationContext
        viewLifecycleOwner.lifecycleScope.launch {
            val candidates = withContext(Dispatchers.IO) {
                val packages = viewModel.state.value.scripts
                    .filter { it.kind == user() }
                    .map { it.packageName } + launcherApps(appCtx)
                scriptChoices(appCtx, packages)
            }

            fun show(needle: String) {
                val trimmed = needle.trim()
                val filtered = if (trimmed.isEmpty()) {
                    candidates
                } else {
                    candidates.filter {
                        it.label.contains(trimmed, ignoreCase = true) ||
                            it.packageName.contains(trimmed, ignoreCase = true)
                    }
                }
                choices.submitList(filtered)
                empty.isVisible = filtered.isEmpty()
            }

            show("")
            input.doAfterTextChanged { show(it?.toString().orEmpty()) }
        }

        pickerDialog?.show()
    }

    companion object {
        private const val MENU_CREATE = 1
        private const val MENU_IMPORT = 2
    }
}

private sealed interface ScriptListItem {
    val stableKey: String

    data class Header(val key: String, val title: String) : ScriptListItem {
        override val stableKey: String = "h:$key"
    }

    data class Hint(val key: String, val text: String) : ScriptListItem {
        override val stableKey: String = "hint:$key"
    }

    data class Row(
        val script: ScriptRow,
        val toggleState: ScriptToggleState,
    ) : ScriptListItem {
        override val stableKey: String = "r:${script.scriptKey()}"
    }
}

private class GroupedScriptAdapter(
    private val context: Context,
    private val onPrimaryClick: (ScriptRow) -> Unit,
    private val onDetailsClick: (ScriptRow) -> Unit,
    private val onToggleChanged: (ScriptRow, Boolean) -> Unit,
) : ListAdapter<ScriptListItem, RecyclerView.ViewHolder>(DIFF) {

    class HeaderHolder(val title: TextView) : RecyclerView.ViewHolder(title)
    class HintHolder(val hint: TextView) : RecyclerView.ViewHolder(hint)

    class RowHolder(view: View) : RecyclerView.ViewHolder(view) {
        val details: View = view.findViewById(R.id.script_details)
        val icon: ImageView = view.findViewById(R.id.scriptIcon)
        val label: TextView = view.findViewById(R.id.scriptLabel)
        val packageName: TextView = view.findViewById(R.id.scriptPackage)
        val meta: TextView = view.findViewById(R.id.scriptMeta)
        val stateText: TextView = view.findViewById(R.id.scriptState)
        val moreButton: MaterialButton = view.findViewById(R.id.scriptMore)
        val switch: MaterialSwitch = view.findViewById(R.id.scriptSwitch)
    }

    override fun getItemViewType(position: Int): Int = when (getItem(position)) {
        is ScriptListItem.Header -> TYPE_HEADER
        is ScriptListItem.Hint -> TYPE_HINT
        is ScriptListItem.Row -> TYPE_ROW
    }

    override fun onCreateViewHolder(parent: ViewGroup, viewType: Int): RecyclerView.ViewHolder {
        val inflater = LayoutInflater.from(parent.context)
        return when (viewType) {
            TYPE_HEADER -> {
                val tv = inflater.inflate(R.layout.item_section_header, parent, false) as TextView
                ViewCompat.setAccessibilityHeading(tv, true)
                HeaderHolder(tv)
            }

            TYPE_HINT -> {
                val tv = inflater.inflate(R.layout.item_section_hint, parent, false) as TextView
                HintHolder(tv)
            }

            else -> {
                val view = inflater.inflate(R.layout.item_script, parent, false)
                val holder = RowHolder(view)
                ViewCompat.setAccessibilityDelegate(
                    holder.details,
                    object : AccessibilityDelegateCompat() {
                        override fun onInitializeAccessibilityNodeInfo(
                            host: View,
                            info: AccessibilityNodeInfoCompat,
                        ) {
                            super.onInitializeAccessibilityNodeInfo(host, info)
                            info.className = Button::class.java.name
                        }
                    }
                )
                holder
            }
        }
    }

    override fun onBindViewHolder(holder: RecyclerView.ViewHolder, position: Int) {
        when (val item = getItem(position)) {
            is ScriptListItem.Header -> (holder as HeaderHolder).title.text = item.title
            is ScriptListItem.Hint -> (holder as HintHolder).hint.text = item.text
            is ScriptListItem.Row -> bindRow(holder as RowHolder, item.script, item.toggleState)
        }
    }

    private fun bindRow(holder: RowHolder, script: ScriptRow, toggleState: ScriptToggleState) {
        val label = scriptLabel(context, script.packageName)
        val pkgText = when (script.packageName) {
            global() -> globalJs()
            user_script() -> userScriptJs()
            else -> script.packageName
        }
        val isUser = script.kind == user()
        val metaText = if (isUser) {
            "${context.getString(R.string.fk_scripts_user_label)} · ${sizeLabel(script.size.toInt())}"
        } else {
            "${context.getString(R.string.fk_scripts_bundled_readonly)} · ${sizeLabel(script.size.toInt())}"
        }

        holder.label.text = label
        holder.packageName.text = pkgText
        holder.meta.text = metaText
        holder.icon.setImageDrawable(
            appIcon(context, script.packageName) ?: ContextCompat.getDrawable(context, R.drawable.ic_description)
        )

        val committedEnabled = when (toggleState) {
            is ScriptToggleState.Ready -> toggleState.enabled
            is ScriptToggleState.Updating -> toggleState.previous
            is ScriptToggleState.Failed -> toggleState.previous
            is ScriptToggleState.Unavailable -> script.enabled
        }

        when (toggleState) {
            is ScriptToggleState.Updating -> {
                holder.stateText.isVisible = true
                holder.stateText.text = context.getString(R.string.fk_scripts_saving)
                holder.stateText.setTextColor(ContextCompat.getColor(context, R.color.text_secondary))
            }

            is ScriptToggleState.Failed -> {
                holder.stateText.isVisible = true
                holder.stateText.text = toggleState.message
                holder.stateText.setTextColor(ContextCompat.getColor(context, R.color.error))
            }

            is ScriptToggleState.Unavailable -> {
                holder.stateText.isVisible = true
                holder.stateText.text = toggleState.reason
                holder.stateText.setTextColor(ContextCompat.getColor(context, R.color.text_secondary))
            }

            is ScriptToggleState.Ready -> {
                holder.stateText.isVisible = false
                holder.stateText.text = ""
            }
        }

        holder.details.contentDescription = "$label, $pkgText, $metaText."
        holder.details.setOnClickListener { onPrimaryClick(script) }
        holder.details.setOnLongClickListener {
            onDetailsClick(script)
            true
        }

        holder.moreButton.contentDescription = context.getString(R.string.fk_scripts_details_cd, label)
        holder.moreButton.setOnClickListener { onDetailsClick(script) }

        holder.switch.setOnCheckedChangeListener(null)
        holder.switch.contentDescription = context.getString(R.string.fk_scripts_enable_cd, label)
        holder.switch.isChecked = committedEnabled
        holder.switch.isEnabled =
            toggleState !is ScriptToggleState.Updating && toggleState !is ScriptToggleState.Unavailable
        ViewCompat.setStateDescription(
            holder.switch,
            when (toggleState) {
                is ScriptToggleState.Updating -> context.getString(R.string.fk_scripts_saving)
                is ScriptToggleState.Failed -> toggleState.message
                is ScriptToggleState.Unavailable -> toggleState.reason
                is ScriptToggleState.Ready -> null
            }
        )
        holder.switch.setOnCheckedChangeListener { _, requested ->
            onToggleChanged(script, requested)
        }
    }

    companion object {
        private const val TYPE_HEADER = 0
        private const val TYPE_HINT = 1
        private const val TYPE_ROW = 2

        private val DIFF = object : DiffUtil.ItemCallback<ScriptListItem>() {
            override fun areItemsTheSame(oldItem: ScriptListItem, newItem: ScriptListItem): Boolean =
                oldItem.stableKey == newItem.stableKey

            override fun areContentsTheSame(oldItem: ScriptListItem, newItem: ScriptListItem): Boolean =
                oldItem == newItem
        }
    }
}

private class ChoiceAdapter(
    private val context: Context,
    private val onClick: (String) -> Unit,
) : ListAdapter<AppChoice, ChoiceAdapter.Holder>(DIFF) {

    class Holder(view: View) : RecyclerView.ViewHolder(view) {
        val icon: ImageView = view.findViewById(R.id.choiceIcon)
        val label: TextView = view.findViewById(R.id.choiceLabel)
        val packageName: TextView = view.findViewById(R.id.choicePackage)
    }

    override fun onCreateViewHolder(parent: ViewGroup, viewType: Int): Holder {
        return Holder(LayoutInflater.from(parent.context).inflate(R.layout.item_choice, parent, false))
    }

    override fun onBindViewHolder(holder: Holder, position: Int) {
        val item = getItem(position)
        holder.label.text = item.label
        holder.packageName.text = when (item.packageName) {
            user_script() -> customScriptRunningOnEveryApp()
            else -> item.packageName
        }
        holder.icon.setImageDrawable(
            appIcon(context, item.packageName) ?: ContextCompat.getDrawable(context, R.drawable.ic_extension)
        )
        holder.itemView.setOnClickListener { onClick(item.packageName) }
    }

    companion object {
        private val DIFF = object : DiffUtil.ItemCallback<AppChoice>() {
            override fun areItemsTheSame(oldItem: AppChoice, newItem: AppChoice) =
                oldItem.packageName == newItem.packageName

            override fun areContentsTheSame(oldItem: AppChoice, newItem: AppChoice) = oldItem == newItem
        }
    }
}
