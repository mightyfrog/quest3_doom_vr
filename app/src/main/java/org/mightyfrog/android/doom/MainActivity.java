package org.mightyfrog.android.doom;

import android.app.NativeActivity;
import android.os.Bundle;
import android.util.Log;
import java.io.File;

public class MainActivity extends NativeActivity {
    private static final String TAG = "QuestDoomVR";

    static {
        try {
            System.loadLibrary("openxr_loader");
        } catch (UnsatisfiedLinkError e) {
            Log.w(TAG, "openxr_loader preload skipped: " + e.getMessage());
        }
    }

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        // Ensure external files directory exists so users can easily adb push custom WADs
        File extDir = getExternalFilesDir(null);
        if (extDir != null && !extDir.exists()) {
            extDir.mkdirs();
        }
        super.onCreate(savedInstanceState);
    }
}
