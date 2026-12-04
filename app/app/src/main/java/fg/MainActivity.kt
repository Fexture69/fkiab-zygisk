package fg

import android.content.ClipData
import android.content.ClipboardManager
import android.content.Context
import android.content.Intent
import android.net.Uri
import android.os.Bundle
import android.text.SpannableString
import android.text.Spanned
import android.text.style.RelativeSizeSpan
import android.view.Menu
import android.view.MenuItem
import android.view.View
import android.widget.Toast
import androidx.activity.viewModels
import androidx.appcompat.app.AppCompatActivity
import androidx.core.view.ViewCompat
import androidx.core.view.WindowCompat
import androidx.core.view.WindowInsetsCompat
import androidx.fragment.app.Fragment
import androidx.fragment.app.FragmentActivity
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.lifecycleScope
import androidx.lifecycle.repeatOnLifecycle
import androidx.viewpager2.adapter.FragmentStateAdapter
import androidx.viewpager2.widget.ViewPager2
import kotlinx.coroutines.launch
import com.fkiab.zygisk.*
import com.fkiab.zygisk.R
import com.fkiab.zygisk.question
import com.fkiab.zygisk.space
import com.fkiab.zygisk.httpsGithubComStalerootFkiabZygisk
import com.fkiab.zygisk.httpsTMeFkiab
import com.fkiab.zygisk.tgResolveDomainFkiab
import com.google.android.material.appbar.MaterialToolbar
import com.google.android.material.bottomnavigation.BottomNavigationView

// the app's three screens, one per bottom navigation item: the module's scope, its scripts and its log
class MainActivity : AppCompatActivity() {

    private lateinit var viewPager: ViewPager2
    private lateinit var bottomNav: BottomNavigationView
    private lateinit var toolbar: MaterialToolbar

    private val viewModel: MainViewModel by viewModels()

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        setContentView(R.layout.activity_main)

        val root = findViewById<View>(R.id.root)
        WindowCompat.getInsetsController(window, root).apply {
            isAppearanceLightStatusBars = false
            isAppearanceLightNavigationBars = false
        }
        root.post {
            val rootWindowInsets = ViewCompat.getRootWindowInsets(root) ?: return@post
            val systemBars = rootWindowInsets.getInsets(WindowInsetsCompat.Type.systemBars())
            // The bottom bar sits in the navigation bar area itself, so the root keeps no
            // bottom padding and the bar's surface fills that strip instead of leaving a gap.
            root.setPadding(systemBars.left, systemBars.top, systemBars.right, 0)
        }

        toolbar = findViewById(R.id.toolbar)
        setSupportActionBar(toolbar)
        supportActionBar?.title = titleText()

        lifecycleScope.launch {
            // root is asked for exactly once for the whole life of the activity, here, before
            // any page has asked for anything: the shell this opens is the one every su command
            // in ModuleFiles is written into, so the root manager sees one request per app run
            // and the title's subtitle can say what that request got.
            startSu()

            // the log stream belongs to the app, not to the log page: it opens here once for
            // the run and fills the buffer while any page is shown, so the page is already full
            // with the log the moment it is opened
            viewModel.startLogcatStreaming()

            repeatOnLifecycle(Lifecycle.State.STARTED) {
                viewModel.state.collect {
                    // the subtitle keeps up with the shell's answer
                    supportActionBar?.subtitle = rootAccessStatus()
                }
            }
        }

        viewPager = findViewById(R.id.viewPager)
        bottomNav = findViewById(R.id.bottomNav)

        // The bar keeps its own background down to the navigation bar, using that height as
        // padding for the labels instead of leaving an empty strip below the app.
        ViewCompat.setOnApplyWindowInsetsListener(bottomNav) { view, insets ->
            val bar = insets.getInsets(WindowInsetsCompat.Type.systemBars()).bottom
            view.setPadding(view.paddingLeft, view.paddingTop, view.paddingRight, bar)
            insets
        }

        viewPager.adapter = ScreensAdapter(this)
        viewPager.offscreenPageLimit = 2
        viewPager.isUserInputEnabled = false

        bottomNav.setOnItemSelectedListener { item ->
            viewPager.setCurrentItem(pageOf(item.itemId), true)
            true
        }

        viewPager.registerOnPageChangeCallback(object : ViewPager2.OnPageChangeCallback() {
            override fun onPageSelected(position: Int) {
                val itemId = itemOf(position)
                if (bottomNav.selectedItemId != itemId) {
                    bottomNav.selectedItemId = itemId
                }

                // the toolbar offers what the new screen can do
                invalidateOptionsMenu()
            }
        })
    }

    override fun onCreateOptionsMenu(menu: Menu): Boolean {
        menuInflater.inflate(R.menu.menu_main, menu)
        return true
    }

    override fun onPrepareOptionsMenu(menu: Menu): Boolean {
        // the toolbar only offers what the current page can do
        val onLogs = viewPager.currentItem == PAGE_LOGS
        val onScope = viewPager.currentItem == PAGE_SCOPE

        menu.findItem(R.id.action_logs_retry)?.isVisible = onLogs

        // the auto-scroll toggle says what it holds: the arrow points at the bar below it
        menu.findItem(R.id.action_autoscroll)?.apply {
            isVisible = onLogs
            isChecked = viewModel.autoScroll
            setIcon(if (viewModel.autoScroll) R.drawable.ic_autoscroll else R.drawable.ic_autoscroll_off)
        }

        menu.findItem(R.id.action_copy_logs)?.isVisible = onLogs

        menu.findItem(R.id.action_github)?.isVisible = onScope
        menu.findItem(R.id.action_telegram)?.isVisible = onScope

        return super.onPrepareOptionsMenu(menu)
    }

    override fun onOptionsItemSelected(item: MenuItem): Boolean {
        return when (item.itemId) {
            R.id.action_logs_retry -> {
                viewModel.retryLogcatStreaming()
                true
            }

            R.id.action_autoscroll -> {
                viewModel.autoScroll = !viewModel.autoScroll
                item.isChecked = viewModel.autoScroll
                item.setIcon(if (viewModel.autoScroll) R.drawable.ic_autoscroll else R.drawable.ic_autoscroll_off)
                true
            }

            R.id.action_copy_logs -> {
                copyLogsToClipboard()
                true
            }

            R.id.action_github -> {
                openUrl(httpsGithubComStalerootFkiabZygisk())
                true
            }

            R.id.action_telegram -> {
                // the tg:// scheme opens the Telegram app itself; t.me falls back to the browser
                try {
                    startActivity(Intent(Intent.ACTION_VIEW, Uri.parse(tgResolveDomainFkiab())))
                } catch (e: Exception) {
                    openUrl(httpsTMeFkiab())
                }
                true
            }

            else -> super.onOptionsItemSelected(item)
        }
    }

    /** Puts the whole log on the clipboard, the way the copy button on the log page asks for it. */
    private fun copyLogsToClipboard() {
        val clipboard = getSystemService(Context.CLIPBOARD_SERVICE) as ClipboardManager
        clipboard.setPrimaryClip(ClipData.newPlainText(comFkiabZygisk(), viewModel.getLogs()))
        Toast.makeText(this, LogsCopied(), Toast.LENGTH_SHORT).show()
    }

    private fun openUrl(url: String) {
        try {
            startActivity(Intent(Intent.ACTION_VIEW, Uri.parse(url)))
        } catch (e: Exception) {
            // no browser installed; nothing else to try
        }
    }

    private fun versionName(): String {
        return try {
            packageManager.getPackageInfo(packageName, 0).versionName ?: question()
        } catch (e: Exception) {
            question()
        }
    }

    /** The module's name with the version alongside, which is all the title has to say. */
    private fun titleText(): CharSequence {
        val name = getString(R.string.title_name)
        val version = versionName()
        val text = SpannableString(name + space() + version)
        val from = name.length + 1

        text.setSpan(RelativeSizeSpan(VERSION_SCALE), from, text.length, Spanned.SPAN_EXCLUSIVE_EXCLUSIVE)

        return text
    }

    private fun pageOf(itemId: Int): Int {
        return when (itemId) {
            R.id.nav_scope -> PAGE_SCOPE
            R.id.nav_logs -> PAGE_LOGS
            else -> PAGE_SCRIPTS
        }
    }

    private fun itemOf(position: Int): Int {
        return when (position) {
            PAGE_SCOPE -> R.id.nav_scope
            PAGE_LOGS -> R.id.nav_logs
            else -> R.id.nav_scripts
        }
    }

    private class ScreensAdapter(activity: FragmentActivity) : FragmentStateAdapter(activity) {

        override fun getItemCount() = PAGE_COUNT

        override fun createFragment(position: Int): Fragment {
            return when (position) {
                PAGE_SCOPE -> ScopeFragment()
                PAGE_SCRIPTS -> ScriptsFragment()
                else -> LogFragment()
            }
        }
    }

    companion object {
        const val PAGE_SCOPE = 0
        const val PAGE_SCRIPTS = 1
        const val PAGE_LOGS = 2

        private const val VERSION_SCALE = 0.6f

        private const val PAGE_COUNT = 3
    }
}
