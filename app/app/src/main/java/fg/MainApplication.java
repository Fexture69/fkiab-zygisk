package fg;

import static androidx.appcompat.app.AppCompatDelegate.MODE_NIGHT_YES;

import android.app.Application;
import androidx.appcompat.app.AppCompatDelegate;

public class MainApplication extends Application {

    @Override
    public void onCreate() {
        super.onCreate();

        // the module's own colours are dark, so the app stays dark whatever the system does
        AppCompatDelegate.setDefaultNightMode(MODE_NIGHT_YES);
    }
}
