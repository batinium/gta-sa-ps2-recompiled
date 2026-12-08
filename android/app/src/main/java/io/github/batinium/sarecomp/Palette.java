// [android] The app's colours, one place for every view (the device dialogs' marks, the retired Java on-screen controls): the
// desktop launcher's own (launcher/ui/theme.h, dark theme) - sunset orange as the primary accent, Grove green as the
// secondary, warm near-black glass, warm white ink. Roles, not hues: ORANGE marks the selection and the right-hand
// controls, GREEN frames, values and the left-hand controls, GLASS fills panels, INK is text, GOLD a highlight, BAD an
// error value.
//
// Text is INK on GLASS, or an accent on GLASS; an accent fill carries GLASS-coloured text (WCAG 2 contrast at full
// opacity: INK on GLASS 16.3:1, ORANGE on GLASS 7.7:1, GREEN on GLASS 8.0:1, GLASS on ORANGE 7.7:1).
package io.github.batinium.sarecomp;

final class Palette {
    private Palette() {}

    static final int GLASS = 0x19141E;   // theme.h surface
    static final int NIGHT = 0x0C0910;   // theme.h night
    static final int ORANGE = 0xFF8A2A;  // theme.h "pink" role in SA: sunset orange
    static final int ORANGE_HI = 0xFFB45C;
    static final int GREEN = 0x4CC27A;   // Grove green
    static final int GOLD = 0xF2D04B;
    static final int INK = 0xF7F2EC;
    static final int DIM = 0xB0A69F;
    static final int BAD = 0xF0605A;

    /** An ARGB colour from an RGB one and an opacity 0..1 */
    static int a(float alpha, int rgb) {
        int al = Math.max(0, Math.min(255, Math.round(alpha * 255)));
        return al << 24 | (rgb & 0xFFFFFF);
    }
}
