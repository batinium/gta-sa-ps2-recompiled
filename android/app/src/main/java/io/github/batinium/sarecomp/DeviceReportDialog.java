// [android] Native layout for the device check and the report after a failed start.
package io.github.batinium.sarecomp;

import android.app.Activity;
import android.app.Dialog;
import android.content.res.ColorStateList;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.RippleDrawable;
import android.text.SpannableStringBuilder;
import android.text.Spanned;
import android.text.style.ForegroundColorSpan;
import android.text.style.StyleSpan;
import android.view.View;
import android.view.ViewGroup;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

final class DeviceReportDialog {
    private final Activity a;

    DeviceReportDialog(Activity activity) {
        a = activity;
    }

    private static int levelColor(DeviceCheck.Level l) {
        return 0xFF000000 | (l == DeviceCheck.Level.FAIL ? Palette.BAD : l == DeviceCheck.Level.WARN ? Palette.GOLD
                : l == DeviceCheck.Level.OK ? Palette.GREEN : Palette.DIM);
    }

    /** The check's items: a coloured mark, the title, what it means and, for a problem, what to do */
    private static CharSequence itemsText(DeviceCheck.Result r) {
        SpannableStringBuilder b = new SpannableStringBuilder();
        for (DeviceCheck.Item i : r.items) {
            int start = b.length();
            b.append(i.level == DeviceCheck.Level.OK ? "● " : i.level == DeviceCheck.Level.WARN ? "▲ "
                    : i.level == DeviceCheck.Level.FAIL ? "✖ " : "ℹ ");
            b.setSpan(new ForegroundColorSpan(levelColor(i.level)), start, b.length(), Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
            start = b.length();
            b.append(i.title);
            b.setSpan(new StyleSpan(android.graphics.Typeface.BOLD), start, b.length(), Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
            b.append(": ").append(i.detail);
            if (i.fix != null && i.level != DeviceCheck.Level.OK)
                b.append("\n    What to do: ").append(i.fix);
            b.append("\n\n");
        }
        return b;
    }

    private int dp(int n) {
        return Math.round(n * a.getResources().getDisplayMetrics().density);
    }

    // The library's navy panel, pale blue controls and a separate verdict colour.
    private static final int PANEL = 0xff10213d, INK = 0xfff1f6ff, DIM = 0xffbdcde4, BLUE = 0xff9dcfff;

    private TextView line(LinearLayout body, CharSequence text, int size, int color, boolean bold) {
        TextView view = new TextView(a);
        view.setText(text);
        view.setTextSize(size);
        view.setTextColor(color);
        if (bold)
            view.setTypeface(Typeface.DEFAULT_BOLD);
        view.setPadding(0, dp(4), 0, dp(4));
        body.addView(view);
        return view;
    }

    private Button action(LinearLayout row, String text, View.OnClickListener onClick) {
        Button b = new Button(a, null, android.R.attr.borderlessButtonStyle);
        b.setAllCaps(false);
        b.setSingleLine(false);
        b.setText(text);
        b.setTextSize(14);
        // Some OEM themes draw light beveled buttons even on a dark dialog.
        boolean primary = text.equals(a.getString(android.R.string.ok));
        GradientDrawable shape = new GradientDrawable();
        shape.setCornerRadius(dp(12));
        shape.setColor(primary ? BLUE : 0xff20395b);
        b.setBackground(new RippleDrawable(ColorStateList.valueOf(0x406398db), shape, null));
        b.setTextColor(primary ? PANEL : INK);
        b.setStateListAnimator(null);
        b.setMinWidth(0);
        b.setMinimumWidth(0);
        b.setMinHeight(dp(48));
        b.setMinimumHeight(dp(48));
        b.setPadding(dp(4), dp(4), dp(4), dp(4));
        b.setOnClickListener(onClick);
        LinearLayout.LayoutParams size = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1);
        size.setMargins(dp(4), dp(4), dp(4), dp(4));
        row.addView(b, size);
        return b;
    }

    // System AlertDialog stacks its buttons on narrow displays, pushing some below
    // the window. Give the report only the space left after measuring its actions.
    void show(String title, String message, DeviceCheck.Result check, Runnable retry, Runnable copy, Runnable share) {
        if (a.isFinishing() || a.isDestroyed())
            return;
        Dialog dialog = new Dialog(a, android.R.style.Theme_Material_Dialog_NoActionBar);
        dialog.setTitle(title);
        dialog.setCanceledOnTouchOutside(true);
        GradientDrawable background = new GradientDrawable();
        background.setColor(PANEL);
        background.setCornerRadius(dp(22));
        dialog.getWindow().setBackgroundDrawable(background);

        LinearLayout panel = new LinearLayout(a);
        panel.setOrientation(LinearLayout.VERTICAL);
        panel.setPadding(dp(12), dp(10), dp(12), dp(8));
        int fill = ViewGroup.LayoutParams.MATCH_PARENT, wrap = ViewGroup.LayoutParams.WRAP_CONTENT;
        ScrollView scroll = new ScrollView(a);
        LinearLayout body = new LinearLayout(a);
        body.setOrientation(LinearLayout.VERTICAL);
        body.setPadding(dp(8), dp(6), dp(8), dp(10));
        scroll.addView(body, fill, wrap);
        panel.addView(scroll, new LinearLayout.LayoutParams(fill, wrap, 1));

        line(body, title, 19, INK, true).setAccessibilityHeading(true);
        if (check != null) {
            line(body, check.summary, 16, levelColor(check.level), true);
            DeviceCheck.Probe probe = DeviceInfo.lastProbe;
            if (probe != null) {
                String facts = "Android " + probe.release;
                if (probe.ramMb > 0)
                    facts += String.format(java.util.Locale.getDefault(), "  ·  %.1f GB", probe.ramMb / 1024.0);
                if (check.gpu != null && check.gpu.apiVersion != 0)
                    facts += "\nVulkan " + DeviceCheck.version(check.gpu.apiVersion);
                line(body, facts, 14, DIM, false);
            }
            // Surface the most important fix immediately. Driver strings, extensions
            // and the full list of warnings are available without sharing anything.
            DeviceCheck.Item problem = check.firstFailure();
            if (problem == null)
                for (DeviceCheck.Item item : check.items)
                    if (item.level == DeviceCheck.Level.WARN && (problem == null || item.title.equals("Chip not tested")))
                        problem = item;
            if (problem != null)
                line(body, problem.detail + (problem.fix == null ? "" : "\n" + problem.fix), 15, INK, false);
            boolean safe = LaunchGuard.safeGraphics(DeviceInfo.logsDir(a), BuildConfig.SA_BUILD_TAG);
            if (safe)
                line(body, "Safe graphics is on since a start that failed: the picture is the same, the game may be slower.",
                        14, DIM, false);

            TextView details = line(body, itemsText(check), 14, DIM, false);
            details.setVisibility(View.GONE);
            details.setTextIsSelectable(true);
            LinearLayout controls = new LinearLayout(a);
            panel.addView(controls, fill, wrap);
            action(controls, "Show details", v -> {
                boolean open = details.getVisibility() != View.VISIBLE;
                details.setVisibility(open ? View.VISIBLE : View.GONE);
                ((Button) v).setText(open ? "Hide details" : "Show details");
                scroll.post(() -> scroll.scrollTo(0, open ? details.getTop() : 0));
            });
            action(controls, safe ? "Safe graphics off" : "Check again", v -> {
                dialog.dismiss();
                if (safe)
                    LaunchGuard.setSafeGraphics(DeviceInfo.logsDir(a), null);
                retry.run();
            });
        } else {
            line(body, message, 15, INK, false);
        }

        View divider = new View(a);
        divider.setBackgroundColor(0x334f8fcf);
        panel.addView(divider, fill, dp(1));
        LinearLayout footer = new LinearLayout(a);
        panel.addView(footer, fill, wrap);
        action(footer, a.getString(android.R.string.copy), v -> copy.run());
        action(footer, "Share", v -> share.run()).setContentDescription("Share report");
        action(footer, a.getString(android.R.string.ok), v -> dialog.dismiss());

        dialog.setContentView(panel);
        dialog.getWindow().setLayout(dp(Math.min(520, a.getResources().getConfiguration().screenWidthDp - 28)), wrap);
        dialog.show();
    }
}
