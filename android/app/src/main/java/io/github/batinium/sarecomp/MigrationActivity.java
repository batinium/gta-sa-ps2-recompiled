// [android] Local backup and restore through Android's document picker. A launch
// always shows the menu. Only a picker result can start a transfer.
package io.github.batinium.sarecomp;

import android.app.Activity;
import android.app.ActivityManager;
import android.content.ActivityNotFoundException;
import android.content.Intent;
import android.content.SharedPreferences;
import android.net.Uri;
import android.os.Bundle;
import android.os.SystemClock;
import android.text.format.Formatter;
import android.view.View;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.file.FileAlreadyExistsException;
import java.nio.file.Path;
import java.util.Map;

public final class MigrationActivity extends Activity {
    private static final int BACKUP = 101, RESTORE = 102, CHECK = 103, COMPARE = 104, CARDS = 105;
    private String legacy;
    private LinearLayout buttons;
    private TextView message;
    private boolean working;
    private long lastProgress;

    public static void open(Activity owner) {
        owner.startActivity(new Intent(owner, MigrationActivity.class));
    }

    private static String title(String id) {
        return "sa".equals(id) ? "San Andreas" : "Liberty City Stories and Vice City Stories";
    }

    private TextView paragraph(LinearLayout body, String words, int size) {
        TextView view = new TextView(this);
        view.setTextSize(size);
        view.setTextColor(0xffe3edff);
        view.setLineSpacing(2, 1.1f);
        view.setText(words);
        view.setPadding(0, 8, 0, 18);
        body.addView(view);
        return view;
    }

    private void choice(String text, int operation) {
        Button control = new Button(this);
        control.setAllCaps(false);
        control.setFilterTouchesWhenObscured(true);
        control.setText(text);
        float scale=getResources().getDisplayMetrics().density;
        boolean primary=operation==BACKUP || operation==RESTORE;
        android.graphics.drawable.GradientDrawable fill=new android.graphics.drawable.GradientDrawable();
        fill.setCornerRadius(16*scale);
        fill.setColor(primary?0xff98caff:0xff182f50);
        control.setTextColor(primary?0xff0b1931:0xffe3edff);
        control.setBackground(new android.graphics.drawable.RippleDrawable(
                android.content.res.ColorStateList.valueOf(0x4488aaff),fill,null));
        control.setMinHeight(Math.round(50*scale));
        LinearLayout.LayoutParams lp=new LinearLayout.LayoutParams(-1,-2);
        lp.topMargin=Math.round(8*scale);
        control.setLayoutParams(lp);
        control.setOnClickListener(v -> {
            if (working) return;
            if (operation == 0) finish();
            else chooseDocument(operation);
        });
        buttons.addView(control);
    }

    @Override protected void onCreate(Bundle state) {
        super.onCreate(state);
        if (!BuildConfig.UNIFIED) {
            switch (getPackageName()) {
                case "io.github.batinium.sarecomp": legacy = "sa"; break;
                case "com.batinium.gtastories": legacy = "stories"; break;
                default: finish(); return;
            }
        }
        ScrollView screen = new ScrollView(this);
        screen.setOnApplyWindowInsetsListener((v,padding)->{
            v.setPadding(padding.getSystemWindowInsetLeft(),padding.getSystemWindowInsetTop(),
                         padding.getSystemWindowInsetRight(),padding.getSystemWindowInsetBottom());
            return padding;
        });
        screen.setBackgroundColor(0xff0b1931);
        LinearLayout body = new LinearLayout(this);
        body.setOrientation(LinearLayout.VERTICAL);
        int inset = Math.round(22 * getResources().getDisplayMetrics().density);
        body.setPadding(inset, inset, inset, inset);
        screen.addView(body);
        setContentView(screen);
        paragraph(body, "DiscTailor", 16).setTextColor(0xff98caff);
        paragraph(body, legacy == null ? "Full transfer backups" : "Back up " + title(legacy), 24)
                .setAccessibilityHeading(true);
        paragraph(body, legacy == null
                ? "Choose a ZIP made with Save a backup ZIP. Restore before opening the project here. "
                  + "Existing projects cannot be overwritten."
                : "Close the game first. Save the ZIP privately on this device, then choose Restore full transfer ZIP "
                  + "in DiscTailor. Your original data stays in this app.", 16);
        message = paragraph(body, "", 15);
        message.setTextColor(0xffa4d3ff);
        message.setAccessibilityLiveRegion(View.ACCESSIBILITY_LIVE_REGION_POLITE);
        buttons = new LinearLayout(this);
        buttons.setOrientation(LinearLayout.VERTICAL);
        body.addView(buttons);
        if (legacy == null) {
            choice("Restore full transfer ZIP", RESTORE);
            choice("Compare with installed data", COMPARE);
            choice("Compare memory cards only", CARDS);
        } else {
            choice("Save a backup ZIP", BACKUP);
        }
        choice("Verify full transfer ZIP", CHECK);
        paragraph(buttons, "Full transfers include supported settings, playtime and inactive mods. "
                + "Extract trusted files from migrated-mods and import through Mods. Choose discs again, "
                + "install game packs separately and sign in again.", 14);
        choice("Done", 0);
    }

    static Intent localDocument(boolean create) {
        return new Intent(create ? Intent.ACTION_CREATE_DOCUMENT : Intent.ACTION_OPEN_DOCUMENT)
                .addCategory(Intent.CATEGORY_OPENABLE)
                .putExtra(Intent.EXTRA_LOCAL_ONLY, true)
                .setType(create ? "application/zip" : "*/*");
    }

    static Uri pickedDocument(Intent data) {
        Uri file = data == null ? null : data.getData();
        return file != null && "content".equals(file.getScheme()) && file.getAuthority() != null ? file : null;
    }

    private void chooseDocument(int operation) {
        Intent picker = localDocument(operation == BACKUP);
        if (operation == BACKUP) picker.putExtra(Intent.EXTRA_TITLE, "DiscTailor-" + legacy + ".zip");
        try {
            startActivityForResult(picker, operation);
        } catch (ActivityNotFoundException unavailable) {
            message.setText("Android's file picker is unavailable.");
        }
    }

    @Override protected void onActivityResult(int request, int result, Intent data) {
        super.onActivityResult(request, result, data);
        if (working || result != RESULT_OK || data == null) return;
        if (request != CHECK && !(legacy == null ? request == RESTORE || request == COMPARE || request == CARDS : request == BACKUP)) return;
        Uri file = pickedDocument(data);
        if (file == null) {
            message.setText("Choose a local file in Android's file picker.");
            return;
        }
        working = true;
        buttons.setVisibility(View.GONE);
        message.setText("Keep this screen open while the backup is checked.");
        new Thread(() -> {
            String outcome;
            try {
                outcome = transfer(request, file);
            } catch (FileAlreadyExistsException conflict) {
                outcome = "Existing data found. Nothing was replaced. Choose Compare to check a previous import.";
            } catch (IOException | RuntimeException failure) {
                if (request == COMPARE || request == CARDS)
                    outcome = "The installed files differ or the backup could not be verified.";
                else if (request == BACKUP)
                    outcome = "Could not verify the new backup. Check free space and move SD card mods to phone storage first. "
                            + "Keep the original app.";
                else
                    outcome = "Could not verify the transfer. Check free space and choose a complete DiscTailor backup.";
            }
            String display = outcome;
            runOnUiThread(() -> {
                working = false;
                buttons.setVisibility(View.VISIBLE);
                message.setText(display);
            });
        }, "local-game-backup").start();
    }

    private void progress(int files, long bytes) {
        long now = SystemClock.elapsedRealtime();
        if (now - lastProgress < 800) return;
        lastProgress = now;
        String size = Formatter.formatFileSize(this, bytes);
        runOnUiThread(() -> message.setText("Checking " + files + " files · " + size));
    }

    static boolean gameRunning(android.content.Context app) {
        ActivityManager manager = app.getSystemService(ActivityManager.class);
        java.util.List<ActivityManager.RunningAppProcessInfo> running =
                manager == null ? null : manager.getRunningAppProcesses();
        if (running == null) return true; // Never write if Android cannot confirm the game is closed.
        for (ActivityManager.RunningAppProcessInfo process : running)
            if ((app.getPackageName() + ":sa_game").equals(process.processName)
                    || (app.getPackageName() + ":stories_game").equals(process.processName))
                return true;
        return false;
    }

    private String transfer(int operation, Uri file) throws IOException {
        Path root = getFilesDir().toPath();
        if (operation == RESTORE && gameRunning(this))
            return "Close the running game and choose your ZIP again.";
        MigrationArchive.Summary saved = null;
        if (operation == BACKUP) {
            Map<String, ?> prefs = getSharedPreferences("touch_controls", MODE_PRIVATE).getAll();
            try (OutputStream target = getContentResolver().openOutputStream(file, "wt")) {
                if (target == null) throw new IOException();
                saved = MigrationArchive.write(root, legacy, prefs, target, this::progress);
            }
        }
        MigrationArchive.Mode mode = operation == RESTORE ? MigrationArchive.Mode.IMPORT
                : operation == CARDS ? MigrationArchive.Mode.COMPARE_CARDS
                : operation == COMPARE ? MigrationArchive.Mode.COMPARE : MigrationArchive.Mode.VERIFY;
        MigrationArchive.Summary report;
        try (InputStream source = getContentResolver().openInputStream(file)) {
            if (source == null) throw new IOException();
            report = MigrationArchive.read(source, root.resolve("projects"), legacy, mode, this::progress, this::restoreControls);
        }
        if (saved != null && !saved.hash.equals(report.hash)) throw new IOException();
        if (operation == CARDS)
            return report.cardFiles == 0 ? "This backup contains no memory-card files."
                    : "Matched "+report.cardFiles+" memory-card files · "+title(report.project);
        String action = operation == RESTORE ? "Imported" : operation == BACKUP ? "Saved and verified"
                : operation == COMPARE ? "Matched" : "Verified";
        return action + " · " + title(report.project) + "\n" + report.files + " files · "
                + Formatter.formatFileSize(this, report.bytes) + " · " + report.mods + " inactive mod files\n"
                + "SHA-256 prefix " + report.hash.substring(0, 16)
                + (operation == RESTORE ? "\nChoose the discs again and install game packs separately." : "");
    }

    private void restoreControls(String project, Map<String, Object> controls) throws IOException {
        SharedPreferences settings = getSharedPreferences(project + "_touch_controls", MODE_PRIVATE);
        SharedPreferences.Editor changes = settings.edit();
        for (Map.Entry<String, Object> control : controls.entrySet()) {
            String key = control.getKey();
            if (settings.contains(key)) throw new FileAlreadyExistsException(project);
            Object value = control.getValue();
            if (value instanceof Integer) changes.putInt(key, (Integer) value);
            else if (value instanceof Boolean) changes.putBoolean(key, (Boolean) value);
            else if (value instanceof Float) changes.putFloat(key, (Float) value);
            else throw new IOException();
        }
        if (!changes.commit()) {
            SharedPreferences.Editor rollback = settings.edit();
            for (String key : controls.keySet()) rollback.remove(key);
            rollback.commit();
            throw new IOException();
        }
    }
}
