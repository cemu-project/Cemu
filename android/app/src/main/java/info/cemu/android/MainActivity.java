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

/** Android frontend scaffold with a Vulkan surface/device capability probe. */
public final class MainActivity extends Activity {
    private static final int REQUEST_OPEN_GAME = 1001;
    private static final String KEY_GAME_URI = "selected_game_uri";

    private TextView selectedFile;
    private TextView status;
    private boolean nativeLibraryAvailable;

    private static native String nativeValidateVulkanSurface(Surface surface);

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

        TextView explanation = new TextView(this);
        explanation.setText("Android ARM64 development build");
        explanation.setTextSize(16);
        explanation.setGravity(Gravity.CENTER);
        LinearLayout.LayoutParams explanationParams = matchWrap();
        explanationParams.topMargin = dp(12);
        root.addView(explanation, explanationParams);

        Button chooseGame = new Button(this);
        chooseGame.setText("Choose game file");
        chooseGame.setOnClickListener(view -> openGamePicker());
        LinearLayout.LayoutParams buttonParams = matchWrap();
        buttonParams.topMargin = dp(20);
        root.addView(chooseGame, buttonParams);

        selectedFile = new TextView(this);
        selectedFile.setTextSize(14);
        selectedFile.setTextIsSelectable(true);
        LinearLayout.LayoutParams fileParams = matchWrap();
        fileParams.topMargin = dp(12);
        root.addView(selectedFile, fileParams);

        SurfaceView surfaceView = new SurfaceView(this);
        surfaceView.getHolder().addCallback(new SurfaceHolder.Callback() {
            @Override
            public void surfaceCreated(SurfaceHolder holder) {
                if (nativeLibraryAvailable) {
                    status.setText(nativeValidateVulkanSurface(holder.getSurface()));
                } else {
                    status.setText("Native Vulkan probe is unavailable. Rebuild the app with the Android NDK installed.");
                }
            }

            @Override
            public void surfaceChanged(SurfaceHolder holder, int format, int width, int height) {
                // The probe validates this surface only; no renderer or swapchain is created yet.
            }

            @Override
            public void surfaceDestroyed(SurfaceHolder holder) {
                status.setText("Vulkan surface released. The emulator renderer is not integrated yet.");
            }
        });
        LinearLayout.LayoutParams surfaceParams = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, dp(220));
        surfaceParams.topMargin = dp(16);
        root.addView(surfaceView, surfaceParams);

        status = new TextView(this);
        status.setTextSize(14);
        status.setText("Waiting for Android surface. This build checks Vulkan compatibility only; it cannot run games yet.");
        LinearLayout.LayoutParams statusParams = matchWrap();
        statusParams.topMargin = dp(12);
        root.addView(status, statusParams);

        setContentView(root);
        restoreSelection();
    }

    private void openGamePicker() {
        Intent intent = new Intent(Intent.ACTION_OPEN_DOCUMENT);
        intent.addCategory(Intent.CATEGORY_OPENABLE);
        intent.setType("*/*");
        startActivityForResult(intent, REQUEST_OPEN_GAME);
    }

    @Override
    protected void onActivityResult(int requestCode, int resultCode, Intent data) {
        super.onActivityResult(requestCode, resultCode, data);
        if (requestCode != REQUEST_OPEN_GAME || resultCode != RESULT_OK || data == null || data.getData() == null) {
            return;
        }

        Uri uri = data.getData();
        int readGrant = data.getFlags() & Intent.FLAG_GRANT_READ_URI_PERMISSION;
        try {
            if ((readGrant & Intent.FLAG_GRANT_READ_URI_PERMISSION) != 0) {
                getContentResolver().takePersistableUriPermission(uri, Intent.FLAG_GRANT_READ_URI_PERMISSION);
            }
        } catch (SecurityException | IllegalArgumentException ignored) {
            // Some document providers grant access only for the current session.
        }

        getPreferences(MODE_PRIVATE).edit().putString(KEY_GAME_URI, uri.toString()).apply();
        displaySelection(uri);
    }

    private void restoreSelection() {
        SharedPreferences preferences = getPreferences(MODE_PRIVATE);
        String saved = preferences.getString(KEY_GAME_URI, null);
        if (saved == null) {
            selectedFile.setText("No game file selected.");
            return;
        }

        Uri uri = Uri.parse(saved);
        try (android.content.res.AssetFileDescriptor descriptor = getContentResolver().openAssetFileDescriptor(uri, "r")) {
            if (descriptor == null) {
                throw new IllegalStateException("Document provider returned no file descriptor");
            }
            displaySelection(uri);
        } catch (Exception exception) {
            preferences.edit().remove(KEY_GAME_URI).apply();
            selectedFile.setText("Previously selected file is no longer accessible. Choose it again.");
        }
    }

    private void displaySelection(Uri uri) {
        selectedFile.setText("Selected file: " + queryDisplayName(uri));
    }

    private String queryDisplayName(Uri uri) {
        try (Cursor cursor = getContentResolver().query(uri, new String[]{OpenableColumns.DISPLAY_NAME}, null, null, null)) {
            if (cursor != null && cursor.moveToFirst()) {
                int column = cursor.getColumnIndex(OpenableColumns.DISPLAY_NAME);
                if (column >= 0) {
                    String name = cursor.getString(column);
                    if (name != null && !name.isEmpty()) {
                        return name;
                    }
                }
            }
        } catch (RuntimeException ignored) {
            // Fall back to the provider URI when metadata is unavailable.
        }
        return uri.getLastPathSegment() == null ? uri.toString() : uri.getLastPathSegment();
    }

    private LinearLayout.LayoutParams matchWrap() {
        return new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
    }

    private int dp(int value) {
        return Math.round(value * getResources().getDisplayMetrics().density);
    }
}
