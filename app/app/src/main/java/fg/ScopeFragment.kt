package fg

import android.content.Context
import android.os.Bundle
import android.view.LayoutInflater
import android.view.MotionEvent
import android.view.View
import android.view.ViewGroup
import android.view.inputmethod.InputMethodManager
import android.widget.ImageView
import android.widget.TextView
import android.widget.Toast
import androidx.activity.OnBackPressedCallback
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
import com.fkiab.zygisk.R
import com.fkiab.zygisk.NothingMatchesThatSearch
import com.google.android.material.bottomsheet.BottomSheetDialog
import com.google.android.material.chip.ChipGroup
import com.google.android.material.materialswitch.MaterialSwitch
import com.google.android.material.textfield.TextInputEditText
import kotlinx.coroutines.launch

/**
 * The scope screen: every app the launcher offers, plus anything the allowlist still names, each
 * with a switch for whether the module is allowed to run inside it. Writing a switch writes the
 * module's own allowlist file, so the page needs the same root the log page asks for.
 */
class ScopeFragment : Fragment() {

    private val viewModel: MainViewModel by activityViewModels()
    private lateinit var adapter: ScopeAdapter
    private lateinit var list: RecyclerView
    private lateinit var search: TextInputEditText

    // the menu sheet of one row, so leaving the page always takes it away
    private var sheet: BottomSheetDialog? = null

    private var query: String = ""
    private var filter: Int? = null
    private var all: List<ScopeRow> = emptyList()

    override fun onCreateView(
        inflater: LayoutInflater,
        container: ViewGroup?,
        savedInstanceState: Bundle?
    ): View {
        val v = inflater.inflate(R.layout.page_scope, container, false)

        list = v.findViewById(R.id.scopeList)
        val empty = v.findViewById<TextView>(R.id.scopeEmpty)
        search = v.findViewById(R.id.scopeSearch)

        adapter = ScopeAdapter(requireContext())
        adapter.onScopeChanged = { item, enabled -> viewModel.setInScope(item, enabled) }
        adapter.onRowClicked = { item -> showRowMenu(item) }

        list.layoutManager = LinearLayoutManager(requireContext())
        list.adapter = adapter
        // no item animations: a row answers a tap by leaving, not by fading, so the next tap
        // of a fast finger lands on the row that is there now, never on one still on its way out
        list.itemAnimator = null

        search.doAfterTextChanged {
            query = it?.toString().orEmpty()
            applyFilters(empty)
        }

        // A focused search is a mode of its own, so back leaves it instead of leaving the app.
        val backToSearch = object : OnBackPressedCallback(false) {
            override fun handleOnBackPressed() = dismissSearch()
        }
        requireActivity().onBackPressedDispatcher.addCallback(viewLifecycleOwner, backToSearch)
        search.setOnFocusChangeListener { _, hasFocus -> backToSearch.isEnabled = hasFocus }

        // Touching the list is "somewhere else", so the keyboard does not linger over it.
        list.addOnItemTouchListener(object : RecyclerView.SimpleOnItemTouchListener() {
            override fun onInterceptTouchEvent(rv: RecyclerView, e: MotionEvent): Boolean {
                if (e.actionMasked == MotionEvent.ACTION_DOWN) dismissSearch()
                return false
            }
        })

        v.findViewById<ChipGroup>(R.id.filterGroup)
            .setOnCheckedStateChangeListener { _, checkedIds ->
                filter = checkedIds.firstOrNull()

                dismissSearch()
                applyFilters(empty)
            }

        viewLifecycleOwner.lifecycleScope.launch {
            repeatOnLifecycle(Lifecycle.State.STARTED) {
                viewModel.state.collect { state ->
                    all = state.scope
                    applyFilters(empty)
                }

                viewModel.rootProblem.collect { problem ->
                    Toast.makeText(requireContext(), problem, Toast.LENGTH_SHORT).show()
                }
            }
        }

        return v
    }

    override fun onResume() {
        super.onResume()

        viewModel.refresh()
    }

    private fun applyFilters(empty: TextView) {
        val needle = query.trim()

        val visible = all.filter { app ->
            val matchesFilter = when (filter) {
                R.id.scopeIn -> app.inScope
                R.id.scopeOut -> !app.inScope
                else -> true
            }
            val matchesQuery = needle.isEmpty() ||
                    app.label.contains(needle, true) ||
                    app.packageName.contains(needle, true)

            matchesFilter && matchesQuery
        }

        adapter.submitList(visible)

        if (visible.isEmpty() && !all.isEmpty()) {
            empty.isVisible = true
            empty.text = NothingMatchesThatSearch()
        } else {
            empty.isVisible = false
            empty.text = ""
        }
    }

    /** Drops the search field's focus and keyboard, keeping whatever was typed. */
    private fun dismissSearch() {
        if (!search.hasFocus()) return

        requireContext().getSystemService(InputMethodManager::class.java)
            ?.hideSoftInputFromWindow(search.windowToken, 0)
        search.clearFocus()
    }

    override fun onDestroyView() {
        sheet?.dismiss()
        sheet = null
        super.onDestroyView()
    }

    /** The sheet a row answers a tap with: what to do with the app itself, beside the switch
     * that only moves it in or out of the module's scope. It wears the app's own sheet shape —
     * the one the script details page wears — the standard bottom sheet of actions: its header
     * names and shows the app, and its two rows say which app they act on. */
    private fun showRowMenu(item: ScopeRow) {
        val context = requireContext()
        val view = layoutInflater.inflate(R.layout.sheet_app_actions, null)

        view.findViewById<ImageView>(R.id.actionIcon).setImageDrawable(
            appIcon(context, item.packageName) ?: context.getDrawable(R.drawable.ic_scope)
        )
        view.findViewById<TextView>(R.id.actionLabel).text = item.label
        view.findViewById<TextView>(R.id.actionPackage).text = item.packageName

        val sheetDialog = BottomSheetDialog(context)
        sheetDialog.setContentView(view)
        // a two-row sheet is as short as it gets: one swipe down dismisses it
        sheetDialog.behavior.skipCollapsed = true
        sheet = sheetDialog

        val forceStop = view.findViewById<TextView>(R.id.forceStopRow)
        forceStop.text = ForceStop()
        forceStop.setOnClickListener {
            viewModel.forceStopApp(item)
            sheetDialog.dismiss()
        }

        val launch = view.findViewById<TextView>(R.id.launchRow)
        launch.text = LaunchTheApp()
        launch.setOnClickListener {
            viewModel.launchApp(item)
            sheetDialog.dismiss()
        }

        sheetDialog.show()
    }
}

private class ScopeAdapter(
    private val context: Context,
) : ListAdapter<ScopeRow, ScopeAdapter.Holder>(DIFF) {

    var onScopeChanged: ((ScopeRow, Boolean) -> Unit)? = null

    /** A tap on the row itself — the menu of what to do with the app. */
    var onRowClicked: ((ScopeRow) -> Unit)? = null

    class Holder(view: View) : RecyclerView.ViewHolder(view) {
        val icon: ImageView = view.findViewById(R.id.scopeIcon)
        val label: TextView = view.findViewById(R.id.scopeLabel)
        val packageName: TextView = view.findViewById(R.id.scopePackage)
        val switch: MaterialSwitch = view.findViewById(R.id.scopeSwitch)
        var isBinding = false
    }

    override fun onCreateViewHolder(parent: ViewGroup, viewType: Int): Holder {
        val holder = Holder(
            LayoutInflater.from(parent.context).inflate(R.layout.item_scope, parent, false)
        )
        // A touched switch retires at once, until the row is bound to the new list: the row
        // is on its way out of a filtered page, and a switch that outlives its row one frame
        // too long lets a fast second tap flip the very app the first tap just moved.
        holder.switch.setOnCheckedChangeListener { button, isChecked ->
            if (holder.isBinding) return@setOnCheckedChangeListener
            val item = button.tag as? ScopeRow ?: return@setOnCheckedChangeListener
            button.isEnabled = false
            onScopeChanged?.invoke(item, isChecked)
        }
        return holder
    }

    override fun onBindViewHolder(holder: Holder, position: Int) {
        val item = getItem(position)

        holder.label.text = item.label
        holder.packageName.text = item.packageName

        holder.icon.setImageDrawable(
            appIcon(context, item.packageName) ?: context.getDrawable(R.drawable.ic_scope)
        )

        holder.switch.tag = item
        holder.switch.isEnabled = true

        // the row answers a tap with its menu; the switch takes its own touches, so only
        // the icon and the names of the row reach this
        holder.itemView.setOnClickListener { onRowClicked?.invoke(item) }

        holder.isBinding = true
        try {
            holder.switch.isChecked = item.inScope
        } finally {
            holder.isBinding = false
        }
    }

    companion object {
        private val DIFF = object : DiffUtil.ItemCallback<ScopeRow>() {
            override fun areItemsTheSame(oldItem: ScopeRow, newItem: ScopeRow) =
                oldItem.packageName == newItem.packageName

            override fun areContentsTheSame(oldItem: ScopeRow, newItem: ScopeRow) = oldItem == newItem
        }
    }
}
