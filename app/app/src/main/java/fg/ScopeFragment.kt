package fg

import android.content.Context
import android.content.Intent
import android.net.Uri
import android.os.Bundle
import android.provider.Settings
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
import com.fkiab.zygisk.R
import com.fkiab.zygisk.databinding.ItemScopeAppBinding
import com.fkiab.zygisk.user
import com.google.android.material.bottomsheet.BottomSheetBehavior
import com.google.android.material.bottomsheet.BottomSheetDialog
import com.google.android.material.button.MaterialButton
import com.google.android.material.chip.Chip
import com.google.android.material.chip.ChipGroup
import com.google.android.material.materialswitch.MaterialSwitch
import com.google.android.material.textfield.TextInputEditText
import kotlinx.coroutines.launch
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale

/**
 * Scope — Package manager environment: find installed apps, toggle committed allowlist membership
 * with explicit Updating/Failed/Unavailable states, and inspect recorded runtime activation
 * evidence in the App actions bottom sheet.
 */
class ScopeFragment : Fragment() {

    private enum class ScopeFilter { SELECTED, ALL, NOT_IN_SCOPE }
    private enum class ScopeSort { NAME, SELECTED_FIRST, PACKAGE }

    private val viewModel: MainViewModel by activityViewModels()
    private lateinit var adapter: ScopeAdapter
    private lateinit var list: RecyclerView
    private lateinit var search: TextInputEditText
    private lateinit var countView: TextView
    private lateinit var filterGroup: ChipGroup
    private lateinit var chipSelected: Chip
    private lateinit var chipAll: Chip
    private lateinit var subfilterBanner: TextView
    private lateinit var emptyContainer: View
    private lateinit var loadingSpinner: ProgressBar
    private lateinit var emptyIcon: ImageView
    private lateinit var emptyTitle: TextView
    private lateinit var emptyMessage: TextView
    private lateinit var emptyAction: MaterialButton

    private var sheet: BottomSheetDialog? = null
    private var sheetPackage: String? = null
    private var sheetBinder: ((UiState, Map<String, TargetEvidence>) -> Unit)? = null

    private var query: String = ""
    private var activeFilter: ScopeFilter = ScopeFilter.ALL
    private var activeSort: ScopeSort = ScopeSort.NAME
    private var hasExplicitFilterChoice = false
    private var appliedInitialSmartDefault = false
    private var syncingChips = false

    private var currentUiState: UiState = UiState()
    private var currentEvidence: Map<String, TargetEvidence> = emptyMap()

    override fun onCreateView(
        inflater: LayoutInflater,
        container: ViewGroup?,
        savedInstanceState: Bundle?,
    ): View {
        val v = inflater.inflate(R.layout.page_scope, container, false)

        val heading = v.findViewById<TextView>(R.id.scopeHeading)
        ViewCompat.setAccessibilityHeading(heading, true)

        countView = v.findViewById(R.id.scopeCount)
        search = v.findViewById(R.id.scopeSearch)
        filterGroup = v.findViewById(R.id.filterGroup)
        chipSelected = v.findViewById(R.id.scopeSelected)
        chipAll = v.findViewById(R.id.scopeAll)
        subfilterBanner = v.findViewById(R.id.scopeSubfilterBanner)
        list = v.findViewById(R.id.scopeList)
        emptyContainer = v.findViewById(R.id.scopeEmptyContainer)
        loadingSpinner = v.findViewById(R.id.scopeLoadingSpinner)
        emptyIcon = v.findViewById(R.id.scopeEmptyIcon)
        emptyTitle = v.findViewById(R.id.scopeEmptyTitle)
        emptyMessage = v.findViewById(R.id.scopeEmptyMessage)
        emptyAction = v.findViewById(R.id.scopeEmptyAction)

        restoreFilterPreference()

        adapter = ScopeAdapter(requireContext())
        adapter.onScopeChanged = { item, requested -> viewModel.setInScope(item, requested) }
        adapter.onRowClicked = { item -> showAppActionsSheet(item.packageName) }

        list.layoutManager = LinearLayoutManager(requireContext())
        list.adapter = adapter
        list.itemAnimator = null

        search.doAfterTextChanged {
            query = it?.toString().orEmpty()
            renderList()
        }

        val backToSearch = object : OnBackPressedCallback(false) {
            override fun handleOnBackPressed() = dismissSearch()
        }
        requireActivity().onBackPressedDispatcher.addCallback(viewLifecycleOwner, backToSearch)
        search.setOnFocusChangeListener { _, hasFocus -> backToSearch.isEnabled = hasFocus }

        list.addOnItemTouchListener(object : RecyclerView.SimpleOnItemTouchListener() {
            override fun onInterceptTouchEvent(rv: RecyclerView, e: MotionEvent): Boolean {
                if (e.actionMasked == MotionEvent.ACTION_DOWN) dismissSearch()
                return false
            }
        })

        filterGroup.setOnCheckedStateChangeListener { _, checkedIds ->
            if (syncingChips) return@setOnCheckedStateChangeListener
            val next = when (checkedIds.firstOrNull()) {
                R.id.scopeSelected -> ScopeFilter.SELECTED
                else -> ScopeFilter.ALL
            }
            setExplicitFilter(next)
            dismissSearch()
        }

        v.findViewById<MaterialButton>(R.id.scopeSortButton).setOnClickListener { anchor ->
            showSortAndFilterMenu(anchor)
        }

        viewLifecycleOwner.lifecycleScope.launch {
            repeatOnLifecycle(Lifecycle.State.STARTED) {
                launch {
                    viewModel.state.collect { state ->
                        currentUiState = state
                        if (!state.isLoading && !appliedInitialSmartDefault) {
                            appliedInitialSmartDefault = true
                            if (!hasExplicitFilterChoice) {
                                activeFilter = if (state.scope.any { it.inScope }) {
                                    ScopeFilter.SELECTED
                                } else {
                                    ScopeFilter.ALL
                                }
                                syncChipUi()
                            }
                        }
                        renderList()
                        sheetBinder?.invoke(currentUiState, currentEvidence)
                    }
                }
                launch {
                    viewModel.targetEvidence.collect { ev ->
                        currentEvidence = ev
                        renderList()
                        sheetBinder?.invoke(currentUiState, currentEvidence)
                    }
                }
                launch {
                    viewModel.rootProblem.collect { problem ->
                        Toast.makeText(requireContext(), problem, Toast.LENGTH_SHORT).show()
                    }
                }
            }
        }

        syncChipUi()
        return v
    }

    override fun onResume() {
        super.onResume()
        viewModel.refresh()
    }

    override fun onDestroyView() {
        sheet?.dismiss()
        sheet = null
        sheetBinder = null
        sheetPackage = null
        super.onDestroyView()
    }

    private fun restoreFilterPreference() {
        val prefs = requireContext().getSharedPreferences(PREFS_NAME, Context.MODE_PRIVATE)
        val saved = prefs.getString(KEY_FILTER, null)
        if (saved != null) {
            hasExplicitFilterChoice = true
            activeFilter = when (saved) {
                ScopeFilter.SELECTED.name -> ScopeFilter.SELECTED
                ScopeFilter.NOT_IN_SCOPE.name -> ScopeFilter.NOT_IN_SCOPE
                else -> ScopeFilter.ALL
            }
        }
        val savedSort = prefs.getString(KEY_SORT, null)
        if (savedSort != null) {
            activeSort = when (savedSort) {
                ScopeSort.SELECTED_FIRST.name -> ScopeSort.SELECTED_FIRST
                ScopeSort.PACKAGE.name -> ScopeSort.PACKAGE
                else -> ScopeSort.NAME
            }
        }
    }

    private fun setExplicitFilter(filter: ScopeFilter) {
        hasExplicitFilterChoice = true
        activeFilter = filter
        requireContext().getSharedPreferences(PREFS_NAME, Context.MODE_PRIVATE)
            .edit()
            .putString(KEY_FILTER, filter.name)
            .apply()
        syncChipUi()
        renderList()
    }

    private fun setSort(sort: ScopeSort) {
        activeSort = sort
        requireContext().getSharedPreferences(PREFS_NAME, Context.MODE_PRIVATE)
            .edit()
            .putString(KEY_SORT, sort.name)
            .apply()
        renderList()
    }

    private fun syncChipUi() {
        syncingChips = true
        when (activeFilter) {
            ScopeFilter.SELECTED -> filterGroup.check(R.id.scopeSelected)
            ScopeFilter.ALL -> filterGroup.check(R.id.scopeAll)
            ScopeFilter.NOT_IN_SCOPE -> filterGroup.check(R.id.scopeAll)
        }
        syncingChips = false

        subfilterBanner.isVisible = activeFilter == ScopeFilter.NOT_IN_SCOPE
        if (activeFilter == ScopeFilter.NOT_IN_SCOPE) {
            subfilterBanner.text = getString(R.string.fk_scope_not_in_scope)
        }
    }

    private fun showSortAndFilterMenu(anchor: View) {
        val popup = PopupMenu(requireContext(), anchor)
        popup.menu.add(0, MENU_SORT_NAME, 0, R.string.fk_scope_sort_name).apply {
            isCheckable = true
            isChecked = activeSort == ScopeSort.NAME
        }
        popup.menu.add(0, MENU_SORT_SELECTED, 1, R.string.fk_scope_sort_selected).apply {
            isCheckable = true
            isChecked = activeSort == ScopeSort.SELECTED_FIRST
        }
        popup.menu.add(0, MENU_SORT_PACKAGE, 2, R.string.fk_scope_sort_package).apply {
            isCheckable = true
            isChecked = activeSort == ScopeSort.PACKAGE
        }
        popup.menu.add(1, MENU_FILTER_NOT_IN_SCOPE, 3, R.string.fk_scope_not_in_scope).apply {
            isCheckable = true
            isChecked = activeFilter == ScopeFilter.NOT_IN_SCOPE
        }
        popup.setOnMenuItemClickListener { item ->
            when (item.itemId) {
                MENU_SORT_NAME -> {
                    setSort(ScopeSort.NAME)
                    true
                }

                MENU_SORT_SELECTED -> {
                    setSort(ScopeSort.SELECTED_FIRST)
                    true
                }

                MENU_SORT_PACKAGE -> {
                    setSort(ScopeSort.PACKAGE)
                    true
                }

                MENU_FILTER_NOT_IN_SCOPE -> {
                    val next = if (activeFilter == ScopeFilter.NOT_IN_SCOPE) {
                        ScopeFilter.ALL
                    } else {
                        ScopeFilter.NOT_IN_SCOPE
                    }
                    setExplicitFilter(next)
                    true
                }

                else -> false
            }
        }
        popup.show()
    }

    private fun renderList() {
        val state = currentUiState
        val selectedCount = state.scope.count { it.inScope }

        countView.text = resources.getQuantityString(R.plurals.fk_selected_count, selectedCount, selectedCount)
        chipSelected.text = getString(R.string.fk_scope_selected_chip, selectedCount)

        if (state.isLoading && state.scope.isEmpty()) {
            list.isVisible = false
            emptyContainer.isVisible = true
            loadingSpinner.isVisible = true
            emptyIcon.isVisible = false
            emptyTitle.text = getString(R.string.fk_scope_loading)
            emptyMessage.text = ""
            emptyAction.isVisible = false
            return
        }

        val needle = query.trim()
        val filtered = state.scope.filter { app ->
            val matchesFilter = when (activeFilter) {
                ScopeFilter.SELECTED -> app.inScope
                ScopeFilter.NOT_IN_SCOPE -> !app.inScope
                ScopeFilter.ALL -> true
            }
            val matchesQuery = needle.isEmpty() ||
                app.label.contains(needle, ignoreCase = true) ||
                app.packageName.contains(needle, ignoreCase = true)
            matchesFilter && matchesQuery
        }

        val sorted = when (activeSort) {
            ScopeSort.NAME -> filtered.sortedBy { it.label.lowercase() }
            ScopeSort.SELECTED_FIRST -> filtered.sortedWith(
                compareByDescending<ScopeRow> { it.inScope }.thenBy { it.label.lowercase() }
            )

            ScopeSort.PACKAGE -> filtered.sortedBy { it.packageName.lowercase() }
        }

        val rows = sorted.map { row ->
            val uiState = state.scopeStates[row.packageName] ?: ScopeUiState.Ready(row.inScope)
            ScopeRowDisplay(
                row = row,
                uiState = uiState,
                evidence = currentEvidence[row.packageName],
            )
        }

        adapter.submitList(rows)

        if (rows.isEmpty()) {
            list.isVisible = false
            emptyContainer.isVisible = true
            loadingSpinner.isVisible = false
            emptyIcon.isVisible = true

            when {
                needle.isNotEmpty() -> {
                    emptyTitle.text = getString(R.string.fk_scope_no_matches_title)
                    emptyMessage.text = getString(R.string.fk_scope_no_matches_hint)
                    emptyAction.isVisible = true
                    emptyAction.text = getString(R.string.fk_clear_search)
                    emptyAction.setOnClickListener {
                        search.setText("")
                        dismissSearch()
                    }
                }

                activeFilter == ScopeFilter.SELECTED -> {
                    emptyTitle.text = getString(R.string.fk_scope_none_selected_title)
                    emptyMessage.text = getString(R.string.fk_scope_none_selected_hint)
                    emptyAction.isVisible = true
                    emptyAction.text = getString(R.string.fk_scope_browse_all)
                    emptyAction.setOnClickListener {
                        setExplicitFilter(ScopeFilter.ALL)
                    }
                }

                else -> {
                    emptyTitle.text = getString(R.string.fk_scope_no_matches_title)
                    emptyMessage.text = getString(R.string.fk_scope_no_matches_hint)
                    emptyAction.isVisible = true
                    emptyAction.text = getString(R.string.fk_scope_all_apps)
                    emptyAction.setOnClickListener {
                        setExplicitFilter(ScopeFilter.ALL)
                    }
                }
            }
        } else {
            list.isVisible = true
            emptyContainer.isVisible = false
        }
    }

    private fun dismissSearch() {
        if (!search.hasFocus()) return
        requireContext().getSystemService(InputMethodManager::class.java)
            ?.hideSoftInputFromWindow(search.windowToken, 0)
        search.clearFocus()
    }

    private fun showAppActionsSheet(packageName: String) {
        val context = requireContext()
        val view = layoutInflater.inflate(R.layout.sheet_app_actions, null)
        val dialog = BottomSheetDialog(context)
        dialog.setContentView(view)
        dialog.behavior.skipCollapsed = true
        dialog.behavior.state = BottomSheetBehavior.STATE_EXPANDED
        sheet = dialog
        sheetPackage = packageName

        val iconView = view.findViewById<ImageView>(R.id.actionIcon)
        val labelView = view.findViewById<TextView>(R.id.actionLabel)
        val pkgView = view.findViewById<TextView>(R.id.actionPackage)
        val scopeSwitch = view.findViewById<MaterialSwitch>(R.id.actionScopeSwitch)
        val scopeSubtext = view.findViewById<TextView>(R.id.actionScopeSubtext)
        val evidenceTitle = view.findViewById<TextView>(R.id.actionEvidenceTitle)
        val evidenceDetail = view.findViewById<TextView>(R.id.actionEvidenceDetail)
        val scriptsSummary = view.findViewById<TextView>(R.id.actionScriptsSummary)
        val viewOutputBtn = view.findViewById<MaterialButton>(R.id.actionViewOutput)
        val launchBtn = view.findViewById<MaterialButton>(R.id.launchRow)
        val appInfoBtn = view.findViewById<MaterialButton>(R.id.appInfoRow)
        val removeScopeBtn = view.findViewById<MaterialButton>(R.id.removeFromScopeRow)
        val forceStopBtn = view.findViewById<MaterialButton>(R.id.forceStopRow)

        ViewCompat.setAccessibilityHeading(labelView, true)

        val timeFmt = SimpleDateFormat("HH:mm:ss", Locale.US)

        fun bind(state: UiState, evidenceMap: Map<String, TargetEvidence>) {
            val row = state.scope.firstOrNull { it.packageName == packageName }
            if (row == null) {
                dialog.dismiss()
                return
            }
            val uiState = state.scopeStates[packageName] ?: ScopeUiState.Ready(row.inScope)
            val evidence = evidenceMap[packageName]
            val rootBlocked = state.rootStatus == RootStatus.DENIED || state.rootStatus == RootStatus.MISSING_SU

            iconView.setImageDrawable(
                appIcon(context, row.packageName) ?: ContextCompat.getDrawable(context, R.drawable.ic_scope)
            )
            labelView.text = row.label
            pkgView.text = row.packageName

            scopeSwitch.setOnCheckedChangeListener(null)
            scopeSwitch.contentDescription = getString(R.string.fk_scope_run_in, row.label)
            val committed = when (uiState) {
                is ScopeUiState.Ready -> uiState.selected
                is ScopeUiState.Updating -> uiState.previous
                is ScopeUiState.Failed -> uiState.previous
                is ScopeUiState.Unavailable -> row.inScope
            }
            scopeSwitch.isChecked = committed
            scopeSwitch.isEnabled = uiState !is ScopeUiState.Updating && uiState !is ScopeUiState.Unavailable
            ViewCompat.setStateDescription(
                scopeSwitch,
                when (uiState) {
                    is ScopeUiState.Updating -> getString(R.string.fk_working)
                    is ScopeUiState.Failed -> uiState.message
                    is ScopeUiState.Unavailable -> uiState.reason
                    is ScopeUiState.Ready -> null
                }
            )
            scopeSwitch.setOnCheckedChangeListener { _, isChecked ->
                viewModel.setInScope(row, isChecked)
            }

            when {
                uiState is ScopeUiState.Updating -> {
                    scopeSubtext.isVisible = true
                    scopeSubtext.text = getString(R.string.fk_working)
                    scopeSubtext.setTextColor(ContextCompat.getColor(context, R.color.text_secondary))
                }

                uiState is ScopeUiState.Failed -> {
                    scopeSubtext.isVisible = true
                    scopeSubtext.text = uiState.message
                    scopeSubtext.setTextColor(ContextCompat.getColor(context, R.color.error))
                }

                uiState is ScopeUiState.Unavailable -> {
                    scopeSubtext.isVisible = true
                    scopeSubtext.text = uiState.reason
                    scopeSubtext.setTextColor(ContextCompat.getColor(context, R.color.text_secondary))
                }

                !row.isInstalled -> {
                    scopeSubtext.isVisible = true
                    scopeSubtext.text = getString(R.string.fk_scope_uninstalled)
                    scopeSubtext.setTextColor(ContextCompat.getColor(context, R.color.warn))
                }

                else -> {
                    scopeSubtext.isVisible = false
                }
            }

            // Runtime evidence panel: strictly separates configuration from observed execution.
            when {
                evidence != null && evidence.outcome == ActivationOutcome.CONFIRMED -> {
                    evidenceTitle.text = getString(R.string.fk_activation_confirmed)
                    evidenceTitle.setTextColor(ContextCompat.getColor(context, R.color.ok))
                    evidenceDetail.text = "${evidence.detail} · ${timeFmt.format(Date(evidence.observedAtMs))}"
                }

                evidence != null && evidence.outcome == ActivationOutcome.ERROR -> {
                    evidenceTitle.text = getString(R.string.fk_activation_error)
                    evidenceTitle.setTextColor(ContextCompat.getColor(context, R.color.error))
                    evidenceDetail.text = "${evidence.detail} · ${timeFmt.format(Date(evidence.observedAtMs))}"
                }

                evidence != null && evidence.outcome == ActivationOutcome.SKIPPED -> {
                    evidenceTitle.text = getString(R.string.fk_activation_skipped)
                    evidenceTitle.setTextColor(ContextCompat.getColor(context, R.color.text_primary))
                    evidenceDetail.text = "${evidence.detail} · ${timeFmt.format(Date(evidence.observedAtMs))}"
                }

                row.inScope -> {
                    evidenceTitle.text = getString(R.string.fk_activation_not_verified)
                    evidenceTitle.setTextColor(ContextCompat.getColor(context, R.color.text_primary))
                    evidenceDetail.text = getString(R.string.fk_activation_no_event)
                }

                else -> {
                    evidenceTitle.text = getString(R.string.fk_scope_not_selected)
                    evidenceTitle.setTextColor(ContextCompat.getColor(context, R.color.text_secondary))
                    evidenceDetail.text = getString(R.string.fk_activation_no_event)
                }
            }

            // Associated scripts for this package.
            val matchingScripts = state.scripts.filter { it.packageName == row.packageName }
            if (matchingScripts.isEmpty()) {
                scriptsSummary.text = getString(R.string.fk_no_associated_scripts)
            } else {
                scriptsSummary.text = matchingScripts.joinToString("\n") { script ->
                    val origin = if (script.kind == user()) {
                        getString(R.string.fk_scripts_user_label)
                    } else {
                        getString(R.string.fk_scripts_bundled_readonly)
                    }
                    val status = getString(
                        if (script.enabled) R.string.fk_script_enabled else R.string.fk_script_disabled
                    )
                    "$origin · $status · ${sizeLabel(script.size.toInt())}"
                }
            }

            viewOutputBtn.setOnClickListener {
                dialog.dismiss()
                viewModel.requestNavigate(MainActivity.PAGE_LOGS)
            }

            val canLaunch = row.isInstalled &&
                context.packageManager.getLaunchIntentForPackage(row.packageName) != null
            launchBtn.isEnabled = canLaunch
            launchBtn.setOnClickListener {
                viewModel.launchApp(row)
                dialog.dismiss()
            }

            appInfoBtn.isEnabled = row.isInstalled
            appInfoBtn.setOnClickListener {
                try {
                    val intent = Intent(
                        Settings.ACTION_APPLICATION_DETAILS_SETTINGS,
                        Uri.fromParts("package", row.packageName, null)
                    )
                    startActivity(intent)
                } catch (_: Exception) {
                    // Settings activity unavailable.
                }
                dialog.dismiss()
            }

            removeScopeBtn.isVisible = !row.isInstalled && row.inScope && !rootBlocked
            removeScopeBtn.setOnClickListener {
                viewModel.setInScope(row, false)
                dialog.dismiss()
            }

            forceStopBtn.isEnabled = row.isInstalled && !rootBlocked
            forceStopBtn.setOnClickListener {
                viewModel.forceStopApp(row)
                dialog.dismiss()
            }
        }

        sheetBinder = ::bind
        dialog.setOnDismissListener {
            sheetBinder = null
            sheetPackage = null
            if (sheet === dialog) sheet = null
        }

        bind(currentUiState, currentEvidence)
        dialog.show()
    }

    companion object {
        private const val PREFS_NAME = "fkzg_scope_prefs"
        private const val KEY_FILTER = "scope_filter"
        private const val KEY_SORT = "scope_sort"
        private const val MENU_SORT_NAME = 1
        private const val MENU_SORT_SELECTED = 2
        private const val MENU_SORT_PACKAGE = 3
        private const val MENU_FILTER_NOT_IN_SCOPE = 4
    }
}

private data class ScopeRowDisplay(
    val row: ScopeRow,
    val uiState: ScopeUiState,
    val evidence: TargetEvidence?,
)

private class ScopeAdapter(
    private val context: Context,
) : ListAdapter<ScopeRowDisplay, ScopeAdapter.Holder>(DIFF) {

    var onScopeChanged: ((ScopeRow, Boolean) -> Unit)? = null
    var onRowClicked: ((ScopeRow) -> Unit)? = null

    class Holder(val binding: ItemScopeAppBinding) : RecyclerView.ViewHolder(binding.root)

    override fun onCreateViewHolder(parent: ViewGroup, viewType: Int): Holder {
        val binding = ItemScopeAppBinding.inflate(LayoutInflater.from(parent.context), parent, false)
        ViewCompat.setAccessibilityDelegate(
            binding.appDetails,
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
        return Holder(binding)
    }

    override fun onBindViewHolder(holder: Holder, position: Int) {
        val display = getItem(position)
        val item = display.row
        val uiState = display.uiState
        val evidence = display.evidence
        val b = holder.binding

        b.appName.text = item.label
        b.packageName.text = item.packageName
        b.appIcon.setImageDrawable(
            appIcon(context, item.packageName) ?: ContextCompat.getDrawable(context, R.drawable.ic_scope)
        )

        // Bind committed state, transitional/error feedback, and accessibility semantics cleanly.
        val committedSelected = when (uiState) {
            is ScopeUiState.Ready -> uiState.selected
            is ScopeUiState.Updating -> uiState.previous
            is ScopeUiState.Failed -> uiState.previous
            is ScopeUiState.Unavailable -> item.inScope
        }

        val stateLine: Pair<String, Int>? = when {
            uiState is ScopeUiState.Updating ->
                context.getString(R.string.fk_working) to R.color.text_secondary
            uiState is ScopeUiState.Failed ->
                uiState.message to R.color.error
            uiState is ScopeUiState.Unavailable ->
                uiState.reason to R.color.text_secondary
            !item.isInstalled ->
                context.getString(R.string.fk_scope_uninstalled) to R.color.warn
            committedSelected && evidence?.outcome == ActivationOutcome.CONFIRMED ->
                context.getString(R.string.fk_activation_confirmed) to R.color.ok
            committedSelected && evidence?.outcome == ActivationOutcome.ERROR ->
                context.getString(R.string.fk_activation_error) to R.color.error
            else -> null
        }

        if (stateLine != null) {
            b.appState.isVisible = true
            b.appState.text = stateLine.first
            b.appState.setTextColor(ContextCompat.getColor(context, stateLine.second))
        } else {
            b.appState.isVisible = false
            b.appState.text = ""
        }

        // Complete, untruncated accessibility announcement for app_details.
        val statusSummary = stateLine?.first
            ?: context.getString(
                if (committedSelected) R.string.fk_scope_in_scope else R.string.fk_scope_not_selected
            )
        b.appDetails.contentDescription =
            "${item.label}, ${item.packageName}, $statusSummary. ${context.getString(R.string.fk_details)}"
        b.appDetails.setOnClickListener { onRowClicked?.invoke(item) }

        // Switch contract: clear old listener -> set committed checked -> set enabled -> set stateDescription -> attach listener.
        b.scopeSwitch.setOnCheckedChangeListener(null)
        b.scopeSwitch.contentDescription = context.getString(R.string.fk_scope_run_in, item.label)
        b.scopeSwitch.isChecked = committedSelected
        b.scopeSwitch.isEnabled = uiState !is ScopeUiState.Updating && uiState !is ScopeUiState.Unavailable
        ViewCompat.setStateDescription(
            b.scopeSwitch,
            when (uiState) {
                is ScopeUiState.Updating -> context.getString(R.string.fk_working)
                is ScopeUiState.Failed -> uiState.message
                is ScopeUiState.Unavailable -> uiState.reason
                is ScopeUiState.Ready -> null
            }
        )
        b.scopeSwitch.setOnCheckedChangeListener { _, requested ->
            onScopeChanged?.invoke(item, requested)
        }
    }

    companion object {
        private val DIFF = object : DiffUtil.ItemCallback<ScopeRowDisplay>() {
            override fun areItemsTheSame(oldItem: ScopeRowDisplay, newItem: ScopeRowDisplay): Boolean =
                oldItem.row.packageName == newItem.row.packageName

            override fun areContentsTheSame(oldItem: ScopeRowDisplay, newItem: ScopeRowDisplay): Boolean =
                oldItem == newItem
        }
    }
}
