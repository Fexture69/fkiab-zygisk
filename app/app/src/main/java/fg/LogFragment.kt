package fg

import android.os.Bundle
import android.view.LayoutInflater
import android.view.View
import android.view.ViewGroup
import android.widget.ScrollView
import android.widget.TextView
import androidx.fragment.app.Fragment
import androidx.fragment.app.activityViewModels
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.lifecycleScope
import androidx.lifecycle.repeatOnLifecycle
import com.fkiab.zygisk.R
import kotlinx.coroutines.launch

// log fragment: the whole log as one text, drawn straight from the buffer the app's stream
// fills; the actions live in the toolbar
class LogFragment : Fragment() {

    lateinit var logcatScroll: ScrollView
    lateinit var logcatView: TextView

    private val viewModel: MainViewModel by activityViewModels()

    override fun onCreateView(
        inflater: LayoutInflater,
        container: ViewGroup?,
        savedInstanceState: Bundle?
    ): View {
        val v = inflater.inflate(
            R.layout.page_logcat,
            container,
            false
        )
        logcatScroll = v.findViewById(R.id.logcatScroll)
        logcatView = v.findViewById(R.id.logcatView)

        // the log text never takes focus: a selectable text view takes it on the first touch,
        // and every later text replacement then scrolls the focused line — the first one — back
        // into sight, which is the jump that throws the reader away from their place;
        // selecting words for copying still works without focus
        logcatView.isFocusable = false
        logcatView.isFocusableInTouchMode = false

        // the buffer is the screen: the page opens onto the whole log the stream holds, at once
        logcatView.text = viewModel.logText.value

        // and it opens at the newest line when the toggle asks for it: the collector only
        // moves the view for text that changed, and this first one is not a change
        if (viewModel.autoScroll) {
            logcatScroll.post {
                logcatScroll.fullScroll(View.FOCUS_DOWN)
            }
        }

        viewLifecycleOwner.lifecycleScope.launch {
            repeatOnLifecycle(Lifecycle.State.STARTED) {
                viewModel.logText.collect { text ->
                    // identical text is left alone: returning to this page re-delivers the
                    // buffer's value, and replacing the text again would move the view the
                    // reader parked with a finger
                    if (logcatView.text != text) {
                        logcatView.text = text

                        // with the toggle off nothing here moves the view: the scroll view
                        // keeps its position when new lines extend the text below the screen,
                        // so the reader stays on the line they were reading. only the toggle
                        // on asks for the newest line to be pulled into sight
                        if (viewModel.autoScroll) {
                            logcatScroll.post {
                                logcatScroll.fullScroll(View.FOCUS_DOWN)
                            }
                        }
                    }
                }
            }
        }

        return v
    }
}
