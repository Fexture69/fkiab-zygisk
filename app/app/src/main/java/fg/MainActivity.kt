package fg

import android.content.Intent
import android.content.res.ColorStateList
import android.content.res.Configuration
import android.net.Uri
import android.os.Bundle
import android.text.SpannableString
import android.text.Spanned
import android.text.style.ForegroundColorSpan
import android.text.style.RelativeSizeSpan
import android.util.Log
import android.view.Menu
import android.view.MenuItem
import android.view.View
import android.widget.Button
import android.widget.ImageView
import android.widget.TextView
import androidx.activity.viewModels
import androidx.appcompat.app.AppCompatActivity
import androidx.core.content.ContextCompat
import androidx.core.view.AccessibilityDelegateCompat
import androidx.core.view.ViewCompat
import androidx.core.view.WindowCompat
import androidx.core.view.WindowInsetsCompat
import androidx.core.view.accessibility.AccessibilityNodeInfoCompat
import androidx.core.view.isVisible
import androidx.fragment.app.Fragment
import androidx.fragment.app.FragmentActivity
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.lifecycleScope
import androidx.lifecycle.repeatOnLifecycle
import androidx.viewpager2.adapter.FragmentStateAdapter
import androidx.viewpager2.widget.ViewPager2
import com.fkiab.zygisk.R
import com.fkiab.zygisk.httpsGithubComStalerootFkiabZygisk
import com.fkiab.zygisk.httpsTMeFkiab
import com.fkiab.zygisk.question
import com.fkiab.zygisk.space
import com.fkiab.zygisk.tgResolveDomainFkiab
import com.google.android.material.appbar.MaterialToolbar
import com.google.android.material.bottomnavigation.BottomNavigationView
import com.google.android.material.navigation.NavigationBarView
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.delay
import kotlinx.coroutines.isActive
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext

/**
 * Main FKZG host shell: compact top bar, evidence-driven module status indicator, three
 * task-focused environments (Scope, Scripts, Output), and adaptive navigation (bottom bar in
 * portrait, navigation rail in landscape).
 */
class MainActivity : AppCompatActivity() {

    private lateinit var viewPager: ViewPager2
    private lateinit var navBar: NavigationBarView
    private lateinit var toolbar: MaterialToolbar
    private lateinit var moduleStatusPanel: View
    private lateinit var statusDot: View
    private lateinit var statusPrimary: TextView
    private lateinit var statusSecondary: TextView
    private lateinit var statusChevron: ImageView

    private val viewModel: MainViewModel by viewModels()

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        WindowCompat.setDecorFitsSystemWindows(window, false)
        setContentView(R.layout.activity_main)

        val root = findViewById<View>(R.id.root)
        val isNight = (resources.configuration.uiMode and Configuration.UI_MODE_NIGHT_MASK) ==
            Configuration.UI_MODE_NIGHT_YES
        WindowCompat.getInsetsController(window, root).apply {
            isAppearanceLightStatusBars = !isNight
            isAppearanceLightNavigationBars = !isNight
        }

        navBar = findViewById(R.id.navBar)
        val isBottomNav = navBar is BottomNavigationView

        ViewCompat.setOnApplyWindowInsetsListener(root) { view, insets ->
            val systemBars = insets.getInsets(WindowInsetsCompat.Type.systemBars())
            if (isBottomNav) {
                view.setPadding(systemBars.left, systemBars.top, systemBars.right, 0)
            } else {
                view.setPadding(systemBars.left, systemBars.top, systemBars.right, systemBars.bottom)
            }
            insets
        }

        if (isBottomNav) {
            ViewCompat.setOnApplyWindowInsetsListener(navBar) { view, insets ->
                val bar = insets.getInsets(WindowInsetsCompat.Type.systemBars()).bottom
                view.setPadding(view.paddingLeft, view.paddingTop, view.paddingRight, bar)
                insets
            }
        }

        toolbar = findViewById(R.id.toolbar)
        setSupportActionBar(toolbar)
        supportActionBar?.title = titleText()
        supportActionBar?.subtitle = null

        moduleStatusPanel = findViewById(R.id.moduleStatusPanel)
        statusDot = findViewById(R.id.statusDot)
        statusPrimary = findViewById(R.id.statusPrimary)
        statusSecondary = findViewById(R.id.statusSecondary)
        statusChevron = findViewById(R.id.statusChevron)

        ViewCompat.setAccessibilityDelegate(
            moduleStatusPanel,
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

        moduleStatusPanel.setOnClickListener {
            if (viewPager.currentItem != PAGE_LOGS) {
                viewPager.setCurrentItem(PAGE_LOGS, true)
            }
        }

        viewPager = findViewById(R.id.viewPager)
        viewPager.adapter = ScreensAdapter(this)
        viewPager.offscreenPageLimit = 2
        // Keep horizontal swipe disabled so horizontal filter scrollers and log text selection work cleanly.
        viewPager.isUserInputEnabled = false

        navBar.setOnItemSelectedListener { item ->
            viewPager.setCurrentItem(pageOf(item.itemId), false)
            true
        }

        viewPager.registerOnPageChangeCallback(object : ViewPager2.OnPageChangeCallback() {
            override fun onPageSelected(position: Int) {
                val itemId = itemOf(position)
                if (navBar.selectedItemId != itemId) {
                    navBar.selectedItemId = itemId
                }
                updateStatusPanelVisibility(position)
                updateModuleStatusPanel()
                invalidateOptionsMenu()
            }
        })

        val initialPage = savedInstanceState?.getInt(KEY_CURRENT_PAGE, PAGE_SCOPE) ?: PAGE_SCOPE
        viewPager.setCurrentItem(initialPage, false)
        navBar.selectedItemId = itemOf(initialPage)
        updateStatusPanelVisibility(initialPage)
        updateModuleStatusPanel()

        lifecycleScope.launch {
            // Request su exactly once per app run, off the main thread.
            val shellStatus = withContext(Dispatchers.IO) { startSu() }
            viewModel.updateRootStatusFromShell(shellStatus)
            viewModel.startLogcatStreaming()
            viewModel.refresh()
        }

        lifecycleScope.launch {
            repeatOnLifecycle(Lifecycle.State.STARTED) {
                launch {
                    viewModel.state.collect {
                        updateModuleStatusPanel()
                    }
                }
                launch {
                    viewModel.moduleActivity.collect {
                        updateModuleStatusPanel()
                    }
                }
                launch {
                    viewModel.navigateToPage.collect { page ->
                        if (page in 0 until PAGE_COUNT) {
                            viewPager.setCurrentItem(page, false)
                        }
                    }
                }
                launch {
                    // Refresh relative "last observed activity" timestamp gently while active.
                    while (isActive) {
                        delay(5_000L)
                        if (viewModel.moduleActivity.value is ModuleActivityState.Responding) {
                            updateModuleStatusPanel()
                        }
                    }
                }
            }
        }
    }

    override fun onSaveInstanceState(outState: Bundle) {
        super.onSaveInstanceState(outState)
        if (::viewPager.isInitialized) {
            outState.putInt(KEY_CURRENT_PAGE, viewPager.currentItem)
        }
    }

    override fun onCreateOptionsMenu(menu: Menu): Boolean {
        menuInflater.inflate(R.menu.menu_main, menu)
        return true
    }

    override fun onOptionsItemSelected(item: MenuItem): Boolean {
        return when (item.itemId) {
            R.id.action_github -> {
                openUrl(httpsGithubComStalerootFkiabZygisk())
                true
            }

            R.id.action_telegram -> {
                try {
                    startActivity(Intent(Intent.ACTION_VIEW, Uri.parse(tgResolveDomainFkiab())))
                } catch (_: Exception) {
                    openUrl(httpsTMeFkiab())
                }
                true
            }

            else -> super.onOptionsItemSelected(item)
        }
    }

    /**
     * Suppresses the duplicated global status panel on Output in landscape or compact/high-font-scale
     * portrait viewports so the diagnostic console retains maximum usable height.
     */
    private fun updateStatusPanelVisibility(page: Int) {
        val cfg = resources.configuration
        val isLandscape = cfg.orientation == Configuration.ORIENTATION_LANDSCAPE
        val isCompactPortrait = cfg.screenHeightDp < 640 || cfg.fontScale >= 1.5f
        val hideOnOutput = page == PAGE_LOGS && (isLandscape || isCompactPortrait)
        moduleStatusPanel.isVisible = !hideOnOutput
    }

    private fun updateModuleStatusPanel() {
        val rootStatus = viewModel.state.value.rootStatus
        val activity = viewModel.moduleActivity.value

        val primaryText: String
        val secondaryText: String
        val dotColorRes: Int

        when (rootStatus) {
            RootStatus.CHECKING -> {
                primaryText = getString(R.string.fk_status_checking_root)
                secondaryText = getString(R.string.fk_module_unknown)
                dotColorRes = R.color.warn
            }

            RootStatus.DENIED -> {
                primaryText = getString(R.string.fk_status_root_denied)
                secondaryText = getString(R.string.fk_status_unavailable)
                dotColorRes = R.color.error
            }

            RootStatus.MISSING_SU -> {
                primaryText = getString(R.string.fk_status_root_missing)
                secondaryText = getString(R.string.fk_status_unavailable)
                dotColorRes = R.color.error
            }

            RootStatus.GRANTED -> {
                when (activity) {
                    is ModuleActivityState.Responding -> {
                        primaryText = getString(R.string.fk_status_module_responding)
                        secondaryText = getString(
                            R.string.fk_status_last_activity,
                            formatRelativeAge(activity.lastObservedMs)
                        )
                        dotColorRes = R.color.ok
                    }

                    ModuleActivityState.Unavailable -> {
                        primaryText = getString(R.string.fk_status_root_granted)
                        secondaryText = getString(R.string.fk_status_unavailable)
                        dotColorRes = R.color.warn
                    }

                    ModuleActivityState.NotVerified -> {
                        primaryText = getString(R.string.fk_status_root_granted)
                        secondaryText = getString(R.string.fk_module_unknown)
                        dotColorRes = R.color.warn
                    }
                }
            }
        }

        statusDot.backgroundTintList =
            ColorStateList.valueOf(ContextCompat.getColor(this, dotColorRes))
        statusPrimary.text = primaryText
        statusSecondary.text = secondaryText
        val onOutput = ::viewPager.isInitialized && viewPager.currentItem == PAGE_LOGS
        statusChevron.isVisible = !onOutput

        moduleStatusPanel.contentDescription = if (onOutput) {
            "$primaryText. $secondaryText."
        } else {
            "$primaryText. $secondaryText. ${getString(R.string.fk_status_open_output)}."
        }
    }

    private fun formatRelativeAge(timestampMs: Long): String {
        val diffSec = ((System.currentTimeMillis() - timestampMs) / 1000L).coerceAtLeast(0L)
        return when {
            diffSec < 3L -> getString(R.string.fk_status_just_now)
            diffSec < 60L -> getString(R.string.fk_status_seconds_ago, diffSec)
            diffSec < 3600L -> getString(R.string.fk_status_minutes_ago, diffSec / 60L)
            else -> getString(R.string.fk_status_hours_ago, diffSec / 3600L)
        }
    }

    private fun openUrl(url: String) {
        // Every browser launch goes through here, so this is the one place that
        // has to refuse a non-web scheme: a script's `// url:` header is author
        // supplied, and `intent:`/`file:` must never reach ACTION_VIEW.
        if (!isSafeHttpUrl(url)) {
            Log.w("FKIAB-APP", "refusing to open a non-http(s) url: $url")
            return
        }
        try {
            startActivity(Intent(Intent.ACTION_VIEW, Uri.parse(url.trim())))
        } catch (_: Exception) {
            // No browser installed.
        }
    }

    private fun versionName(): String {
        return try {
            packageManager.getPackageInfo(packageName, 0).versionName ?: question()
        } catch (_: Exception) {
            question()
        }
    }

    private fun titleText(): CharSequence {
        val name = getString(R.string.app_name)
        val version = versionName()
        val text = SpannableString(name + space() + version)
        val from = name.length + 1

        text.setSpan(RelativeSizeSpan(VERSION_SCALE), from, text.length, Spanned.SPAN_EXCLUSIVE_EXCLUSIVE)
        text.setSpan(
            ForegroundColorSpan(ContextCompat.getColor(this, R.color.text_tertiary)),
            from,
            text.length,
            Spanned.SPAN_EXCLUSIVE_EXCLUSIVE
        )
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

        private const val KEY_CURRENT_PAGE = "current_page"
        private const val VERSION_SCALE = 0.58f
        private const val PAGE_COUNT = 3
    }
}
