-repackageclasses 'fg'

# Application and manifest-declared Activities (including exported fake billing activity fg.ff)
-keep public class fg.MainApplication {
    public <init>();
}
-keep public class fg.ff {
    public <init>();
}
-keep public class * extends android.app.Activity {
    public <init>();
}

# Fragments and ViewModels instantiated via reflection
-keep public class * extends androidx.fragment.app.Fragment {
    public <init>();
}
-keep public class * extends androidx.lifecycle.ViewModel {
    public <init>();
}
-keep public class * extends androidx.lifecycle.AndroidViewModel {
    public <init>(android.app.Application);
}
