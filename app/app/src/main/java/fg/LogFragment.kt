package fg

import android.content.ClipData
import android.content.ClipboardManager
import android.content.Context
import android.os.Bundle
import android.os.Parcelable
import android.text.SpannableStringBuilder
import android.text.Spanned
import android.text.style.ForegroundColorSpan
import android.view.LayoutInflater
import android.view.View
import android.view.ViewGroup
import android.widget.TextView
import android.widget.Toast
import androidx.activity.result.contract.ActivityResultContracts
import androidx.core.content.ContextCompat
import androidx.core.os.BundleCompat
import androidx.core.view.ViewCompat
import androidx.core.view.isVisible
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
import com.fkiab.zygisk.comFkiabZygisk
import com.fkiab.zygisk.databinding.FragmentOutputBinding
import com.fkiab.zygisk.databinding.ItemLogGroupBinding
import com.google.android.material.bottomsheet.BottomSheetBehavior
import com.google.android.material.bottomsheet.BottomSheetDialog
import com.google.android.material.button.MaterialButton
import com.google.android.material.materialswitch.MaterialSwitch
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale

/**
 * Diagnostic Output console: structured process-session event stream backed by RecyclerView +
 * ListAdapter with stable IDs, off-thread filtering, pause/history scroll anchoring, raw copy/SAF
 * export, and explicit TalkBack semantics.
 */
class LogFragment : Fragment() {

    private var _binding: FragmentOutputBinding? = null
    private val binding get() = _binding!!

    private val viewModel: MainViewModel by activityViewModels()
    private lateinit var adapter: LogGroupAdapter
    private lateinit var layoutManager: LinearLayoutManager
    private var optionsSheet: BottomSheetDialog? = null

    private var pendingLayoutState: Parcelable? = null
    private var pendingRenderJob: Job? = null
    private var lastAnnouncedStatus: String? = null
    private var lastRenderedGroupCount = 0
    private var userDragging = false
    private var syncChipSelection = false

    private val exportLauncher =
        registerForActivityResult(ActivityResultContracts.CreateDocument("text/plain")) { uri ->
            if (uri == null) return@registerForActivityResult
            val raw = viewModel.getLogs()
            viewLifecycleOwner.lifecycleScope.launch {
                val ok = withContext(Dispatchers.IO) {
                    try {
                        requireContext().contentResolver.openOutputStream(uri)?.use { stream ->
                            stream.write(raw.toByteArray(Charsets.UTF_8))
                        }
                        true
                    } catch (_: Exception) {
                        false
                    }
                }
                Toast.makeText(
                    requireContext(),
                    if (ok) R.string.fk_exported_output else R.string.fk_export_failed,
                    Toast.LENGTH_SHORT
                ).show()
            }
        }

    override fun onCreateView(
        inflater: LayoutInflater,
        container: ViewGroup?,
        savedInstanceState: Bundle?,
    ): View {
        _binding = FragmentOutputBinding.inflate(inflater, container, false)
        pendingLayoutState = savedInstanceState?.let {
            BundleCompat.getParcelable(it, KEY_LIST_STATE, Parcelable::class.java)
        }

        val controls = binding.outputControls
        val stream = binding.outputStream

        ViewCompat.setAccessibilityHeading(controls.outputHeading, true)
        ViewCompat.setAccessibilityPaneTitle(stream.logList, getString(R.string.fk_log_region))

        adapter = LogGroupAdapter(requireContext())
        layoutManager = LinearLayoutManager(requireContext()).apply {
            stackFromEnd = false
        }
        stream.logList.layoutManager = layoutManager
        stream.logList.adapter = adapter
        stream.logList.itemAnimator = null

        stream.logList.addOnScrollListener(object : RecyclerView.OnScrollListener() {
            override fun onScrollStateChanged(recyclerView: RecyclerView, newState: Int) {
                when (newState) {
                    RecyclerView.SCROLL_STATE_DRAGGING -> userDragging = true
                    RecyclerView.SCROLL_STATE_IDLE -> {
                        if (userDragging) {
                            userDragging = false
                            val atBottom = !recyclerView.canScrollVertically(1)
                            viewModel.setReadingHistory(!atBottom)
                        }
                    }
                }
            }

            override fun onScrolled(recyclerView: RecyclerView, dx: Int, dy: Int) {
                if (userDragging && dy < 0) {
                    viewModel.setReadingHistory(true)
                }
            }
        })

        controls.pauseResume.setOnClickListener {
            viewModel.togglePause()
        }

        controls.outputOptions.setOnClickListener {
            showOptionsSheet()
        }

        controls.logFilters.setOnCheckedStateChangeListener { _, checkedIds ->
            if (syncChipSelection) return@setOnCheckedStateChangeListener
            val next = when (checkedIds.firstOrNull()) {
                R.id.filter_js -> LogFilter.JS
                R.id.filter_errors -> LogFilter.ERRORS
                else -> LogFilter.ALL
            }
            viewModel.setOutputFilter(next)
        }

        stream.showNewEvents.setOnClickListener {
            viewModel.jumpToLatest()
            scrollToLatest()
        }

        viewLifecycleOwner.lifecycleScope.launch {
            repeatOnLifecycle(Lifecycle.State.STARTED) {
                viewModel.output.collect { state ->
                    scheduleRender(state)
                }
            }
        }

        return binding.root
    }

    override fun onSaveInstanceState(outState: Bundle) {
        super.onSaveInstanceState(outState)
        if (_binding != null && ::layoutManager.isInitialized) {
            outState.putParcelable(KEY_LIST_STATE, layoutManager.onSaveInstanceState())
        }
    }

    override fun onDestroyView() {
        pendingRenderJob?.cancel()
        pendingRenderJob = null
        optionsSheet?.dismiss()
        optionsSheet = null
        _binding = null
        super.onDestroyView()
    }

    private fun scheduleRender(state: OutputState) {
        pendingRenderJob?.cancel()
        pendingRenderJob = viewLifecycleOwner.lifecycleScope.launch {
            // Light 100ms batching when already live to keep RecyclerView diffs smooth under burst load.
            if (lastRenderedGroupCount > 0 && state.connection == StreamConnectionState.LIVE) {
                delay(UI_BATCH_MS)
            }
            val filtered = withContext(Dispatchers.Default) {
                LogSessionAggregator.filterGroups(state.displayedGroups, state.filter)
            }
            if (_binding == null) return@launch
            renderState(state, filtered)
        }
    }

    private fun renderState(state: OutputState, filtered: List<LogGroupItem>) {
        val controls = binding.outputControls
        val stream = binding.outputStream

        // Keep chip checked state aligned with ViewModel across rotation/navigation.
        val targetChipId = when (state.filter) {
            LogFilter.ALL -> R.id.filter_all
            LogFilter.JS -> R.id.filter_js
            LogFilter.ERRORS -> R.id.filter_errors
        }
        if (controls.logFilters.checkedChipId != targetChipId) {
            syncChipSelection = true
            controls.logFilters.check(targetChipId)
            syncChipSelection = false
        }

        // Update polite live region ONLY when status text actually transitions.
        val statusText = when {
            state.connection == StreamConnectionState.ROOT_REQUIRED ->
                getString(R.string.fk_root_required)
            state.connection == StreamConnectionState.ERROR ->
                getString(R.string.fk_output_unavailable)
            state.isPaused ->
                getString(R.string.fk_display_paused)
            state.readingHistory ->
                getString(R.string.fk_reading_history)
            state.connection == StreamConnectionState.LIVE && state.totalLines > 0 ->
                getString(R.string.fk_live_output)
            else ->
                getString(R.string.fk_waiting)
        }
        if (statusText != lastAnnouncedStatus) {
            lastAnnouncedStatus = statusText
            controls.streamStatus.text = statusText
        }

        val statusColor = when {
            state.connection == StreamConnectionState.ROOT_REQUIRED ||
                state.connection == StreamConnectionState.ERROR -> R.color.error
            state.isPaused -> R.color.warn
            state.connection == StreamConnectionState.LIVE && !state.readingHistory -> R.color.ok
            else -> R.color.text_secondary
        }
        controls.streamStatus.setTextColor(ContextCompat.getColor(requireContext(), statusColor))

        // Non-live-region event counter & buffer-trimmed notice.
        val visibleLines = filtered.sumOf { it.lines.size }
        if (state.totalLines > 0 || state.bufferTrimmed) {
            controls.eventCount.isVisible = true
            val baseCount = if (state.filter == LogFilter.ALL) {
                resources.getQuantityString(R.plurals.fk_events_count, state.totalLines, state.totalLines)
            } else {
                "$visibleLines / ${
                    resources.getQuantityString(R.plurals.fk_events_count, state.totalLines, state.totalLines)
                }"
            }
            controls.eventCount.text = if (state.bufferTrimmed) {
                "$baseCount · ${getString(R.string.fk_buffer_trimmed)}"
            } else {
                baseCount
            }
        } else {
            controls.eventCount.isVisible = false
        }

        // Default waiting state disables Pause; once events exist (or paused), enable Pause/Resume.
        val canPause = state.totalLines > 0 || state.isPaused
        controls.pauseResume.isEnabled = canPause
        controls.pauseResume.text = getString(if (state.isPaused) R.string.fk_resume else R.string.fk_pause)

        // Mutually exclusive logList vs outputEmpty.
        val hasVisibleGroups = filtered.isNotEmpty()
        stream.logList.isVisible = hasVisibleGroups
        stream.outputEmpty.isVisible = !hasVisibleGroups

        if (!hasVisibleGroups) {
            bindEmptyState(state)
        } else {
            val shouldFollowTail = state.followTail &&
                !state.isPaused &&
                !state.readingHistory &&
                !hasActiveTextSelection()

            val prevCount = lastRenderedGroupCount
            lastRenderedGroupCount = filtered.size

            adapter.submitList(filtered) {
                if (_binding == null) return@submitList
                val savedState = pendingLayoutState
                if (savedState != null) {
                    pendingLayoutState = null
                    layoutManager.onRestoreInstanceState(savedState)
                } else if (shouldFollowTail && (filtered.size >= prevCount || prevCount == 0)) {
                    scrollToLatest()
                }
            }
        }

        // Show "New events / Resume" control when paused or reading history with unseen items.
        val unseen = state.unseenCount
        val showNewButton = hasVisibleGroups && (state.isPaused || (state.readingHistory && unseen > 0))
        stream.showNewEvents.isVisible = showNewButton
        if (showNewButton) {
            val label = if (unseen > 0) {
                "${resources.getQuantityString(R.plurals.fk_new_events_count, unseen, unseen)} · ${
                    getString(if (state.isPaused) R.string.fk_resume else R.string.fk_new_events)
                }"
            } else {
                getString(R.string.fk_resume)
            }
            stream.showNewEvents.text = label
        }
    }

    private fun bindEmptyState(state: OutputState) {
        val stream = binding.outputStream
        when {
            state.connection == StreamConnectionState.ROOT_REQUIRED -> {
                stream.emptyTitle.text = getString(R.string.fk_root_required)
                stream.emptyMessage.text = state.errorDetail
                    ?: getString(R.string.fk_root_required_output_hint)
                stream.emptyAction.isVisible = false
                stream.emptyAction.setOnClickListener(null)
            }

            state.connection == StreamConnectionState.ERROR -> {
                stream.emptyTitle.text = getString(R.string.fk_output_unavailable)
                stream.emptyMessage.text = state.errorDetail ?: getString(R.string.fk_output_unavailable)
                stream.emptyAction.isVisible = true
                stream.emptyAction.text = getString(R.string.fk_retry)
                stream.emptyAction.setOnClickListener { viewModel.retryLogcatStreaming() }
            }

            state.totalLines > 0 && state.filter != LogFilter.ALL -> {
                stream.emptyTitle.text = getString(R.string.fk_empty_filter)
                stream.emptyMessage.text = getString(R.string.fk_empty_filter_hint)
                stream.emptyAction.isVisible = true
                stream.emptyAction.text = getString(R.string.fk_show_all)
                stream.emptyAction.setOnClickListener { viewModel.setOutputFilter(LogFilter.ALL) }
            }

            else -> {
                stream.emptyTitle.text = getString(R.string.fk_no_events)
                stream.emptyMessage.text = getString(R.string.fk_no_events_hint)
                stream.emptyAction.isVisible = true
                stream.emptyAction.text = getString(R.string.fk_go_to_scope)
                stream.emptyAction.setOnClickListener {
                    viewModel.requestNavigate(MainActivity.PAGE_SCOPE)
                }
            }
        }
    }

    private fun hasActiveTextSelection(): Boolean {
        val rv = _binding?.outputStream?.logList ?: return false
        for (i in 0 until rv.childCount) {
            val child = rv.getChildAt(i)
            val linesView = child.findViewById<TextView>(R.id.group_lines)
            if (linesView != null && linesView.hasSelection()) {
                return true
            }
        }
        return false
    }

    private fun scrollToLatest() {
        val rv = _binding?.outputStream?.logList ?: return
        val count = adapter.itemCount
        if (count <= 0) return
        rv.post {
            val currentCount = adapter.itemCount
            if (currentCount > 0 && !hasActiveTextSelection()) {
                rv.scrollToPosition(currentCount - 1)
            }
        }
    }

    private fun showOptionsSheet() {
        val context = requireContext()
        val view = layoutInflater.inflate(R.layout.sheet_output_options, null)
        val dialog = BottomSheetDialog(context)
        dialog.setContentView(view)
        dialog.behavior.skipCollapsed = true
        dialog.behavior.state = BottomSheetBehavior.STATE_EXPANDED
        optionsSheet = dialog

        val state = viewModel.output.value
        val hasAny = state.totalLines > 0
        val visibleText = viewModel.getVisibleLogs()
        val hasVisible = visibleText.isNotEmpty()

        val followSwitch = view.findViewById<MaterialSwitch>(R.id.followTailSwitch)
        followSwitch.isChecked = state.followTail && !state.isPaused && !state.readingHistory
        followSwitch.setOnCheckedChangeListener { _, isChecked ->
            viewModel.setFollowTail(isChecked)
            if (isChecked) scrollToLatest()
        }

        view.findViewById<MaterialButton>(R.id.optCopyVisible).apply {
            isEnabled = hasVisible
            setOnClickListener {
                copyText(visibleText)
                dialog.dismiss()
            }
        }

        view.findViewById<MaterialButton>(R.id.optCopyAll).apply {
            isEnabled = hasAny
            setOnClickListener {
                copyText(viewModel.getLogs())
                dialog.dismiss()
            }
        }

        view.findViewById<MaterialButton>(R.id.optExport).apply {
            isEnabled = hasAny
            setOnClickListener {
                val stamp = SimpleDateFormat("yyyyMMdd-HHmmss", Locale.US).format(Date())
                exportLauncher.launch("fkzg-output-$stamp.log")
                dialog.dismiss()
            }
        }

        view.findViewById<MaterialButton>(R.id.optClearView).apply {
            isEnabled = hasAny
            setOnClickListener {
                viewModel.clearViewBuffer()
                Toast.makeText(context, R.string.fk_view_cleared, Toast.LENGTH_SHORT).show()
                dialog.dismiss()
            }
        }

        view.findViewById<MaterialButton>(R.id.optRestartStream).apply {
            isEnabled = state.connection != StreamConnectionState.ROOT_REQUIRED
            setOnClickListener {
                viewModel.retryLogcatStreaming()
                dialog.dismiss()
            }
        }

        dialog.show()
    }

    private fun copyText(text: String) {
        if (text.isEmpty()) return
        val clipboard = requireContext().getSystemService(Context.CLIPBOARD_SERVICE) as ClipboardManager
        clipboard.setPrimaryClip(ClipData.newPlainText(comFkiabZygisk(), text))
        Toast.makeText(requireContext(), R.string.fk_copied_output, Toast.LENGTH_SHORT).show()
    }

    companion object {
        private const val KEY_LIST_STATE = "output_list_state"
        private const val UI_BATCH_MS = 100L
    }
}

private class LogGroupAdapter(
    private val context: Context,
) : ListAdapter<LogGroupItem, LogGroupAdapter.Holder>(DIFF) {

    private val timeFormat = SimpleDateFormat("HH:mm:ss", Locale.US)
    private val labelCache = HashMap<String, String>()

    init {
        setHasStableIds(true)
    }

    class Holder(val binding: ItemLogGroupBinding) : RecyclerView.ViewHolder(binding.root)

    override fun getItemId(position: Int): Long = getItem(position).id

    override fun onCreateViewHolder(parent: ViewGroup, viewType: Int): Holder {
        val binding = ItemLogGroupBinding.inflate(LayoutInflater.from(parent.context), parent, false)
        ViewCompat.setAccessibilityHeading(binding.groupHeading, true)
        return Holder(binding)
    }

    override fun onBindViewHolder(holder: Holder, position: Int) {
        val item = getItem(position)
        val b = holder.binding

        val outcomeLabel = when (item.outcome) {
            LogGroupOutcome.ACTIVATED -> "ACTIVATED"
            LogGroupOutcome.SKIPPED -> "SKIPPED"
            LogGroupOutcome.ERROR -> "ERROR"
            LogGroupOutcome.WARN -> "WARN"
            LogGroupOutcome.JS -> "JS"
            LogGroupOutcome.INFO -> "INFO"
        }
        val outcomeColorRes = when (item.outcome) {
            LogGroupOutcome.ACTIVATED -> R.color.ok
            LogGroupOutcome.SKIPPED -> R.color.code_muted
            LogGroupOutcome.ERROR -> R.color.log_error
            LogGroupOutcome.WARN -> R.color.log_warn
            LogGroupOutcome.JS -> R.color.log_js
            LogGroupOutcome.INFO -> R.color.log_info
        }

        val appDisplay = item.packageName?.let { pkg ->
            labelCache.getOrPut(pkg) { scopeLabel(context, pkg) }
        }
        val titlePrefix = when {
            appDisplay != null -> appDisplay
            item.pid != null -> "Process ${item.pid}"
            else -> "Module event"
        }
        val chunkSuffix = if (item.totalChunks > 1) " (${item.chunkIndex + 1}/${item.totalChunks})" else ""

        val headingBuilder = SpannableStringBuilder()
        headingBuilder.append(outcomeLabel)
        headingBuilder.setSpan(
            ForegroundColorSpan(ContextCompat.getColor(context, outcomeColorRes)),
            0,
            outcomeLabel.length,
            Spanned.SPAN_EXCLUSIVE_EXCLUSIVE
        )
        headingBuilder.append("  ·  ")
        headingBuilder.append(titlePrefix)
        headingBuilder.append(chunkSuffix)
        b.groupHeading.text = headingBuilder

        val metaParts = ArrayList<String>(4)
        item.pid?.let { metaParts.add("PID $it") }
        item.packageName?.let { pkg ->
            if (pkg != appDisplay) metaParts.add(pkg)
        }
        item.summary?.let { metaParts.add(it) }
        metaParts.add("Received ${timeFormat.format(Date(item.firstReceiptMs))}")
        b.groupMeta.text = metaParts.joinToString(" · ")

        b.groupLines.text = formatRawLines(item.lines)
    }

    /**
     * Preserves raw original lines verbatim for selection and copying, coloring only the severity
     * label prefix rather than entire paragraphs.
     */
    private fun formatRawLines(events: List<LogEvent>): CharSequence {
        val builder = SpannableStringBuilder()
        val colorInfo = ContextCompat.getColor(context, R.color.log_info)
        val colorWarn = ContextCompat.getColor(context, R.color.log_warn)
        val colorError = ContextCompat.getColor(context, R.color.log_error)
        val colorJs = ContextCompat.getColor(context, R.color.log_js)

        for (i in events.indices) {
            if (i > 0) builder.append('\n')
            val start = builder.length
            val ev = events[i]
            builder.append(ev.raw)

            val colon = ev.raw.indexOf(':')
            val labelEnd = if (colon > 0) start + colon + 1 else minOf(start + 2, builder.length)
            val color = when (ev.severity) {
                LogSeverity.ERROR -> colorError
                LogSeverity.WARN -> colorWarn
                LogSeverity.JS -> colorJs
                LogSeverity.INFO -> colorInfo
                LogSeverity.OTHER -> null
            }
            if (color != null && labelEnd > start) {
                builder.setSpan(
                    ForegroundColorSpan(color),
                    start,
                    labelEnd,
                    Spanned.SPAN_EXCLUSIVE_EXCLUSIVE
                )
            }
        }
        return builder
    }

    companion object {
        private val DIFF = object : DiffUtil.ItemCallback<LogGroupItem>() {
            override fun areItemsTheSame(oldItem: LogGroupItem, newItem: LogGroupItem): Boolean =
                oldItem.id == newItem.id

            override fun areContentsTheSame(oldItem: LogGroupItem, newItem: LogGroupItem): Boolean =
                oldItem == newItem
        }
    }
}
