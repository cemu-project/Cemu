package info.cemu.android;

import android.app.Activity;
import android.content.Intent;
import android.content.SharedPreferences;
import android.database.Cursor;
import android.net.Uri;
import android.os.Bundle;
import android.provider.OpenableColumns;
import android.view.Gravity;
import android.view.Surface;
import android.view.SurfaceHolder;
import android.view.SurfaceView;
import android.view.ViewGroup;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.TextView;

public final class MainActivity extends Activity {
    private static final int REQUEST_OPEN_GAME = 1001;
    private static final String KEY_GAME_URI = "selected_game_uri";

    private TextView selectedFile;
    private TextView status;
    private volatile SurfaceView surfaceView;
    private volatile boolean nativeLibraryAvailable;
    private volatile boolean frameRequested;

    private static native boolean nativeAttachSurface(Surface surface);
    private static native void nativeDetachSurface();
    private static native void nativeRenderFrame();
    private static native void nativeDestroy();

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        try {
            System.loadLibrary("cemu_android");
            nativeLibraryAvailable = true;
        } catch (UnsatisfiedLinkError error) {
            nativeLibraryAvailable = false;
        }

        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setGravity(Gravity.CENTER_HORIZONTAL);
        int padding = dp(24);
        root.setPadding(padding, padding, padding, padding);

        TextView title = new TextView(this);
        title.setText("Cemu Android");
        title.setTextSize(28);
        title.setGravity(Gravity.CENTER);
        root.addView(title, matchWrap());

        Button chooseGame = new Button(this);
        chooseGame.setText("Choose game file");
        chooseGame.setOnClickListener(view -> openGamePicker());
        LinearLayout.LayoutParams buttonParams = matchWrap();
        buttonParams.topMargin = dp(16);
        root.addView(chooseGame, buttonParams);

        selectedFile = new TextView(this);
        selectedFile.setTextSize(14);
        selectedFile.setTextIsSelectable(true);
        root.addView(selectedFile, matchWrap());

        surfaceView = new SurfaceView(this);
        surfaceView.getHolder().addCallback(new SurfaceHolder.Callback() {
            @Override
            public void surfaceCreated(SurfaceHolder holder) {
                if (!nativeLibraryAvailable) {
                    status.setText("Native library unavailable.");
                    return;
                }
                if (nativeAttachSurface(holder.getSurface())) {
                    status.setText("Vulkan surface and swapchain initialized. Game loading is not implemented yet.");
                    frameRequested = true;
                    surfaceView.post(new FrameRunnable());
                } else {
                    status.setText("Vulkan initialization failed. Verify a Vulkan 1.1 swapchain-capable device.");
                }
            }

            @Override
            public void surfaceChanged(SurfaceHolder holder, int format, int width, int height) {
                if (nativeLibraryAvailable)
                    nativeAttachSurface(holder.getSurface());
            }

            @Override
            public void surfaceDestroyed(SurfaceHolder holder) {
                frameRequested = false;
                if (nativeLibraryAvailable)
                    nativeDetachSurface();
            }
        });
        LinearLayout.LayoutParams surfaceParams = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, dp(220));
        surfaceParams.topMargin = dp(12);
        root.addView(surfaceView, surfaceParams);

        status = new TextView(this);
        status.setTextSize(14);
        status.setText("Waiting for Android Vulkan surface.");
        LinearLayout.LayoutParams statusParams = matchWrap();
        statusParams.topMargin = dp(12);
        root.addView(status, statusParams);

        setContentView(root);
        restoreSelection();
    }

    private final class FrameRunnable implements Runnable {
        @Override
        public void run() {
            if (!frameRequested)
                return;
            nativeRenderFrame();
            if (surfaceView != null)
                surfaceView.postOnAnimation(this);
        }
    }

    private void openGamePicker() {
        Intent intent = new Intent(Intent.ACTION_OPEN_DOCUMENT);
        intent.addCategory(Intent.CATEGORY_OPENABLE);
        intent.setType("*/*");
        intent.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION | Intent.FLAG_GRANT_PERSISTABLE_URI_PERMISSION);
        startActivityForResult(intent, REQUEST_OPEN_GAME);
    }

    @Override
    protected void onActivityResult(int requestCode, int resultCode, Intent data) {
        super.onActivityResult(requestCode, resultCode, data);
        if (requestCode != REQUEST_OPEN_GAME || resultCode != RESULT_OK || data == null || data.getData() == null)
            return;

        Uri uri = data.getData();
        int grantedFlags = data.getFlags() & Intent.FLAG_GRANT_READ_URI_PERMISSION;
        boolean persisted = false;
        if ((data.getFlags() & Intent.FLAG_GRANT_PERSISTABLE_URI_PERMISSION) != 0 && grantedFlags != 0) {
            try {
                getContentResolver().takePersistableUriPermission(uri, grantedFlags);
                persisted = true;
            } catch (SecurityException | IllegalArgumentException ignored) {
                // Some document providers grant access only for the current session.
            }
        }

        SharedPreferences preferences = getPreferences(MODE_PRIVATE);
        if (persisted)
            preferences.edit().putString(KEY_GAME_URI, uri.toString()).apply();
        else
            preferences.edit().remove(KEY_GAME_URI).apply();

        selectedFile.setText("Selected file: " + queryDisplayName(uri)
                + (persisted ? "" : " (available for this session only)"));
    }

    private void restoreSelection() {
        String saved = getPreferences(MODE_PRIVATE).getString(KEY_GAME_URI, null);
        if (saved == null) {
            selectedFile.setText("No game file selected.");
            return;
        }

        Uri uri = Uri.parse(saved);
        try (android.content.res.AssetFileDescriptor descriptor =
                     getContentResolver().openAssetFileDescriptor(uri, "r")) {
            if (descriptor == null)
                throw new IllegalStateException("Document provider returned no file descriptor");
            selectedFile.setText("Selected file: " + queryDisplayName(uri));
        } catch (Exception exception) {
            getPreferences(MODE_PRIVATE).edit().remove(KEY_GAME_URI).apply();
            selectedFile.setText("Previously selected file is no longer accessible. Choose it again.");
        }
    }

    private String queryDisplayName(Uri uri) {
        try (Cursor cursor = getContentResolver().query(uri,
                new String[]{OpenableColumns.DISPLAY_NAME}, null, null, null)) {
            if (cursor != null && cursor.moveToFirst()) {
                int column = cursor.getColumnIndex(OpenableColumns.DISPLAY_NAME);
                if (column >= 0) {
                    String name = cursor.getString(column);
                    if (name != null && !name.isEmpty())
                        return name;
                }
            }
        } catch (RuntimeException ignored) {
            // Use the URI path as a fallback.
        }
        return uri.getLastPathSegment() == null ? uri.toString() : uri.getLastPathSegment();
    }

    @Override
    protected void onDestroy() {
        frameRequested = false;
        if (nativeLibraryAvailable)
            nativeDestroy();
        super.onDestroy();
    }

    private LinearLayout.LayoutParams matchWrap() {
        return new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
    }

    private int dp(int value) {
        return Math.round(value * getResources().getDisplayMetrics().density);
    }
}
