package fg

import android.content.Context
import android.content.Intent
import android.net.Uri
import android.os.Bundle
import android.app.Dialog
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
import com.fkiab.zygisk.Cancel
import com.fkiab.zygisk.NewScript
import com.fkiab.zygisk.NothingMatchesThatSearch
import com.fkiab.zygisk.ViewSource
import com.fkiab.zygisk.bundled
import com.fkiab.zygisk.comFkiabZygisk
import com.fkiab.zygisk.disabled
import com.fkiab.zygisk.enabled
import com.fkiab.zygisk.global
import com.fkiab.zygisk.globalJs
import com.fkiab.zygisk.running
import com.fkiab.zygisk.customScriptRunningOnEveryApp
import com.fkiab.zygisk.s4a9f2e
import com.fkiab.zygisk.user
import com.fkiab.zygisk.EditTheModuleScopeOrItsScriptsNeedsRootTheAppRunsSuForItAndTc64acc
import com.google.android.material.bottomsheet.BottomSheetDialog
import com.google.android.material.button.MaterialButton
import com.google.android.material.chip.ChipGroup
import com.google.android.material.dialog.MaterialAlertDialogBuilder
import com.google.android.material.floatingactionbutton.ExtendedFloatingActionButton
import com.google.android.material.materialswitch.MaterialSwitch
import com.google.android.material.textfield.TextInputEditText
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext

// the scripts screen: every script file the module has, with a switch to run or not run it
class ScriptsFragment : Fragment() {

    private val viewModel: MainViewModel by activityViewModels()
    private lateinit var adapter: ScriptAdapter
    private lateinit var list: RecyclerView
    private lateinit var search: TextInputEditText
    private var pickerDialog: Dialog? = null
    private var sheet: BottomSheetDialog? = null

    private var query: String = ""
    private var filter: String? = null
    private var all: List<ScriptRow> = emptyList()

    override fun onCreateView(
        inflater: LayoutInflater,
        container: ViewGroup?,
        savedInstanceState: Bundle?
    ): View {
        val v = inflater.inflate(R.layout.page_scripts, container, false)

        list = v.findViewById(R.id.scriptsList)
        val empty = v.findViewById<TextView>(R.id.scriptsEmpty)
        val newScript = v.findViewById<ExtendedFloatingActionButton>(R.id.newScriptButton)
        search = v.findViewById(R.id.searchInput)

        adapter = ScriptAdapter(requireContext()) { script ->
            // the module's own scripts are read-only: their sheet shows what is on the device.
            // a user script opens in the editor, which is where it can be written.
            if (script.kind == user()) {
                openEditor(script.packageName)
            } else {
                showDetails(script)
            }
        }
        adapter.onEnabledChanged = { item, enabled -> viewModel.setScriptEnabled(item, enabled) }

        list.layoutManager = LinearLayoutManager(requireContext())
        list.adapter = adapter
        // no item animations, same as the scope page: a fast tap never meets a moving row
        list.itemAnimator = null

        newScript.setOnClickListener { pickPackage() }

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
                filter = when (checkedIds.firstOrNull()) {
                    R.id.filterBundled -> bundled()
                    R.id.filterUser -> user()
                    else -> null
                }

                dismissSearch()
                applyFilters(empty)
            }

        viewLifecycleOwner.lifecycleScope.launch {
            repeatOnLifecycle(Lifecycle.State.STARTED) {
                viewModel.state.collect { state ->
                    all = state.scripts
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

    override fun onDestroyView() {
        pickerDialog?.dismiss()
        pickerDialog = null
        sheet?.dismiss()
        sheet = null
        super.onDestroyView()
    }

    private fun applyFilters(empty: TextView) {
        val needle = query.trim()

        val visible = all.filter { script ->
            val matchesFilter = filter == null || script.kind == filter
            val label = scriptLabel(requireContext(), script.packageName)
            val matchesQuery = needle.isEmpty() ||
                    script.packageName.contains(needle, true) ||
                    label.contains(needle, true)

            matchesFilter && matchesQuery
        }

        adapter.submitList(visible)

        if (visible.isEmpty()) {
            // there is nothing to list: either nothing matches or nothing could be read
            empty.isVisible = true
            empty.text = if (viewModel.state.value.rootNeeded) {
                EditTheModuleScopeOrItsScriptsNeedsRootTheAppRunsSuForItAndTc64acc()
            } else if (!all.isEmpty()) {
                NothingMatchesThatSearch()
            } else {
                ""
            }
        } else {
            empty.isVisible = false
            empty.text = ""
        }
    }

    /** The editor for one package's user script. */
    private fun openEditor(packageName: String) {
        startActivity(ScriptEditorActivity.intent(requireContext(), packageName))
    }


    /** The sheet a bundled script opens: its size, when it was written and what is on the device. */
    private fun showDetails(script: ScriptRow) {
        val view = layoutInflater.inflate(R.layout.sheet_script_details, null)
        val context = requireContext()

        view.findViewById<ImageView>(R.id.detailIcon).setImageDrawable(
            appIcon(context, script.packageName) ?: context.getDrawable(R.drawable.ic_description)
        )
        view.findViewById<TextView>(R.id.detailLabel).text =
            scriptLabel(context, script.packageName)
        view.findViewById<TextView>(R.id.detailPackage).text = when (script.packageName) {
            global() -> globalJs()
            user_script() -> userScriptJs()
            else -> script.packageName
        }

        val sheetDialog = BottomSheetDialog(context)
        sheetDialog.setContentView(view)
        // This sheet is short, so its collapsed size is its expanded size: without skipping that
        // state a swipe down parks there and looks ignored. Skipping it makes one swipe dismiss.
        sheetDialog.behavior.skipCollapsed = true
        sheet = sheetDialog

        // the button is the script's own link: `// url:` in its header block says where it goes,
        // and a script that says none has no button to offer
        val linkButton = view.findViewById<MaterialButton>(R.id.detailLink)
        val url = script.url.orEmpty()

        when {
            url.isEmpty() -> linkButton.isVisible = false

            else -> {
                linkButton.isVisible = true
                linkButton.text = linkLabel(url)
                linkButton.setOnClickListener {
                    openLink(url)
                    sheetDialog.dismiss()
                }
            }
        }

        sheetDialog.show()

        bindDetails(view, script)
    }

    /** The sheet's own text: which side the script sits on, its size, when it was written. */
    private fun bindDetails(view: View, script: ScriptRow) {
        val kind = if (script.kind == user()) user() else bundled()

        val meta = mutableListOf(kind, sizeLabel(script.size.toInt()))
        view.findViewById<TextView>(R.id.meta).text = meta.joinToString(s4a9f2e())

        view.findViewById<TextView>(R.id.detailStatus).text =
            if (script.enabled) enabled() else disabled()

        // the day the file was written, in the device's own timezone: a file that carries no
        // date has nothing to show
        val modifiedRow = view.findViewById<View>(R.id.detailModifiedRow)
        modifiedRow.isVisible = script.modifiedAt.isNotBlank()
        view.findViewById<TextView>(R.id.detailModified).text = script.modifiedAt

        // what the script's own header block says about it: nothing when it says none
        view.findViewById<TextView>(R.id.detailDescription).text = script.description.orEmpty()
    }

    /** Button text the script's `// url:` header leads to: market links name the market, anything else is an app page on the web. */
    private fun linkLabel(url: String): String {
        val host = Uri.parse(url).host?.removePrefix(www())?.lowercase() ?: return ViewAppPage()

        return when {
            host == playGoogleCom() -> ViewOnGooglePlay()
            host.endsWith(cafebazaarIr()) -> ViewOnCafeBazaar()
            host.endsWith(myketIr()) -> ViewOnMyket()
            host.endsWith(galaxyStore()) -> ViewOnGalaxyStore()
            host.endsWith(appgalleryHuaweiCom()) -> ViewOnAppgallery()
            host.endsWith(fDroidOrg()) -> ViewOnFDroid()
            host.endsWith(apkpureCom()) -> ViewOnApkpure()
            host.endsWith(aptoideCom()) -> ViewOnAptoide()
            host.endsWith(amazonCom()) -> ViewOnAmazonAppstore()
            host.endsWith(appsAppleCom()) || host.endsWith(itunesAppleCom()) -> ViewOnAppleAppStore()
            host.endsWith(microsoftCom()) -> ViewOnMicrosoftStore()
            host.endsWith(githubCom()) -> ViewOnGithub()
            host.endsWith(gitlabCom()) -> ViewOnGitlab()
            host == tMe() -> ViewOnTelegram()
            else -> ViewAppPage()
        }
    }

    /** Opens the link the way the device can: the market app through its own deep link when it is installed, otherwise the plain web address in a browser. */
    private fun openLink(url: String) {
        val uri = Uri.parse(url)
        val host = uri.host?.removePrefix(www())?.lowercase()

        val market = when {
            host == playGoogleCom() -> com_android_vending()
            host?.endsWith(fDroidOrg()) == true -> orgFdroidFdroid()
            host?.endsWith(apkpureCom()) == true -> comApkpureAegon()
            host?.endsWith(aptoideCom()) == true -> cmAptoidePt()
            host?.endsWith(myketIr()) == true -> ir_mservices_market()
            host?.endsWith(cafebazaarIr()) == true -> com_farsitel_bazaar()
            else -> null
        }

        if (market != null) {
            val marketIntent = Intent(Intent.ACTION_VIEW, uri).setPackage(market)
            if (marketIntent.resolveActivity(requireContext().packageManager) != null) {
                try {
                    startActivity(marketIntent)
                    return
                } catch (e: Exception) {
                    // the market refused: the web address is left to try
                }
            }
        }

        try {
            startActivity(Intent(Intent.ACTION_VIEW, uri))
        } catch (e: Exception) {
            // no browser installed; there is nothing else to try
        }
    }

    /** Drops the search field's focus and keyboard, keeping whatever was typed. */
    private fun dismissSearch() {
        if (!search.hasFocus()) return

        requireContext().getSystemService(InputMethodManager::class.java)
            ?.hideSoftInputFromWindow(search.windowToken, 0)
        search.clearFocus()
    }

    // ---- new script picker -----------------------------------------------------

    /** Asks which app the new script is for, instead of making the user type a package name. */
    private fun pickPackage() {
        val view = layoutInflater.inflate(R.layout.dialog_new_script, null)
        val input = view.findViewById<TextInputEditText>(R.id.searchInput)
        val choiceList = view.findViewById<RecyclerView>(R.id.choiceList)
        val empty = view.findViewById<TextView>(R.id.choiceEmpty)

        val choices = ChoiceAdapter(requireContext()) { packageName ->
            pickerDialog?.dismiss()
            openEditor(packageName)
        }

        choiceList.layoutManager = LinearLayoutManager(requireContext())
        choiceList.adapter = choices

        pickerDialog = MaterialAlertDialogBuilder(requireContext())
            .setTitle(NewScript())
            .setView(view)
            .setNegativeButton(Cancel(), null)
            .create()

        val context = requireContext().applicationContext

        viewLifecycleOwner.lifecycleScope.launch {
            val candidates = withContext(Dispatchers.IO) { candidates(context) }

            fun show(needle: String) {
                val trimmed = needle.trim()

                val filtered = if (trimmed.isEmpty()) {
                    candidates
                } else {
                    candidates.filter {
                        it.label.contains(trimmed, true) || it.packageName.contains(trimmed, true)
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

    private fun candidates(context: Context): List<AppChoice> {
        val packages = viewModel.state.value.scripts
            .filter { it.kind == user() }
            .map { it.packageName } + launcherApps(context)

        return scriptChoices(context, packages)
    }
}

private class ChoiceAdapter(
    private val context: Context,
    private val onClick: (String) -> Unit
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
            appIcon(context, item.packageName) ?: context.getDrawable(R.drawable.ic_extension)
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

private class ScriptAdapter(
    private val context: Context,
    private val onClick: (ScriptRow) -> Unit
) : ListAdapter<ScriptRow, ScriptAdapter.Holder>(DIFF) {

    var onEnabledChanged: ((ScriptRow, Boolean) -> Unit)? = null

    class Holder(view: View) : RecyclerView.ViewHolder(view) {
        val icon: ImageView = view.findViewById(R.id.scriptIcon)
        val label: TextView = view.findViewById(R.id.scriptLabel)
        val packageName: TextView = view.findViewById(R.id.scriptPackage)
        val meta: TextView = view.findViewById(R.id.scriptMeta)
        val switch: MaterialSwitch = view.findViewById(R.id.scriptSwitch)
        var isBinding = false
    }

    override fun onCreateViewHolder(parent: ViewGroup, viewType: Int): Holder {
        val holder = Holder(LayoutInflater.from(parent.context).inflate(R.layout.item_script, parent, false))
        // same retirement as the scope page: the touched switch answers once, and only the
        // next bind brings it back
        holder.switch.setOnCheckedChangeListener { button, isChecked ->
            if (holder.isBinding) return@setOnCheckedChangeListener
            val item = button.tag as? ScriptRow ?: return@setOnCheckedChangeListener
            button.isEnabled = false
            onEnabledChanged?.invoke(item, isChecked)
        }
        return holder
    }

    override fun onBindViewHolder(holder: Holder, position: Int) {
        val item = getItem(position)

        holder.label.text = scriptLabel(context, item.packageName)

        holder.packageName.text = when (item.packageName) {
            global() -> globalJs()
            user_script() -> userScriptJs()
            else -> item.packageName
        }

        val kind = if (item.kind == user()) user() else bundled()

        val parts = mutableListOf(kind, sizeLabel(item.size.toInt()))

        holder.meta.text = parts.joinToString(s4a9f2e())

        holder.icon.setImageDrawable(
            appIcon(context, item.packageName) ?: context.getDrawable(R.drawable.ic_description)
        )

        holder.switch.tag = item
        holder.switch.isEnabled = true

        holder.isBinding = true
        try {
            holder.switch.isChecked = item.enabled
        } finally {
            holder.isBinding = false
        }

        holder.itemView.setOnClickListener { onClick(item) }
    }

    companion object {
        private val DIFF = object : DiffUtil.ItemCallback<ScriptRow>() {
            override fun areItemsTheSame(oldItem: ScriptRow, newItem: ScriptRow) =
                oldItem.kind == newItem.kind && oldItem.packageName == newItem.packageName

            override fun areContentsTheSame(oldItem: ScriptRow, newItem: ScriptRow) = oldItem == newItem
        }
    }
}
