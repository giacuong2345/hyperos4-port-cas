package org.cas.fod;

/**
 * Thay lớp đọc cảm ứng của dịch vụ vân tay cas-fod.
 *
 * Bản gốc tách từng dòng getevent bằng biểu thức chính quy và báo cho hai luồng khác ở mọi khung
 * chạm, kể cả khi đang cuộn ở chỗ không liên quan. Lớp này đọc thẳng ba cột cuối của dòng và chỉ
 * trả về khung nào có thể đổi được trạng thái đốm sáng: từ lúc đặt ngón vào vùng cảm biến tới khung
 * đầu tiên rời vùng đó. Các khung còn lại dịch vụ vốn chỉ dùng để tắt một đốm sáng đang tắt sẵn.
 */
public final class TouchFrames {
    public static final class Frame {
        public final int action;   // 0 đặt xuống, 1 nhấc lên, 2 giữ, 3 huỷ
        public final int count;
        public final int id;
        public final float x;
        public final float y;

        Frame(int action, int count, int id, float x, float y) {
            this.action = action;
            this.count = count;
            this.id = id;
            this.x = x;
            this.y = y;
        }
    }

    private static final int SLOTS = 10;
    private final int[] ids = new int[SLOTS];
    private final float[] xs = new float[SLOTS];
    private final float[] ys = new float[SLOTS];
    private int slot;
    private int previousCount;
    private int previousId = -1;
    private boolean waitAllUp;
    private boolean tracking;      // đã báo một lần đặt ngón trong vùng, chưa báo khung kết thúc

    public TouchFrames() {
        for (int i = 0; i < SLOTS; i++) {
            ids[i] = -1;
            xs[i] = ys[i] = Float.NaN;
        }
    }

    public Frame accept(String s) {
        // ba cột cuối: loại, tên, giá trị
        int e3 = back(s, s.length(), true), b3 = back(s, e3, false);
        int e2 = back(s, b3, true), b2 = back(s, e2, false);
        int e1 = back(s, b2, true), b1 = back(s, e1, false);
        if (b1 == e1) return null;

        if (is(s, b2, e2, "SYN_DROPPED")) {
            for (int i = 0; i < SLOTS; i++) ids[i] = -1;
            previousId = -1;
            previousCount = 0;
            return relevant(new Frame(3, 0, -1, Float.NaN, Float.NaN));
        }
        if (is(s, b1, e1, "EV_ABS")) {
            // chỉ bốn tên này được dùng; độ rộng, lực nhấn... bỏ qua ngay
            boolean sl = is(s, b2, e2, "ABS_MT_SLOT");
            boolean id = !sl && is(s, b2, e2, "ABS_MT_TRACKING_ID");
            boolean x = !sl && !id && is(s, b2, e2, "ABS_MT_POSITION_X");
            boolean y = !sl && !id && !x && is(s, b2, e2, "ABS_MT_POSITION_Y");
            if (!sl && !id && !x && !y) return null;
            int v = 0;
            if (b3 == e3 || e3 - b3 > 8) return null;
            for (int i = b3; i < e3; i++) {
                int d = Character.digit(s.charAt(i), 16);
                if (d < 0) return null;
                v = v << 4 | d;
            }
            if (sl) {
                slot = v >= 0 && v < SLOTS ? v : -1;
            } else if (slot >= 0) {
                if (id) {
                    if (ids[slot] != v) xs[slot] = ys[slot] = Float.NaN;
                    ids[slot] = v;
                } else if (x) {
                    xs[slot] = v;
                } else {
                    ys[slot] = v;
                }
            }
            return null;
        }
        if (!is(s, b1, e1, "EV_SYN") || !is(s, b2, e2, "SYN_REPORT")) return null;

        int count = 0, last = -1;
        for (int i = 0; i < SLOTS; i++) {
            if (ids[i] >= 0) {
                count++;
                last = i;
            }
        }
        int id = last < 0 ? -1 : ids[last];
        if (count > 1) waitAllUp = true;
        int action = count == 0 ? 1 : waitAllUp ? 3
                : previousCount == 0 || id != previousId ? 0 : 2;
        if (count == 0) waitAllUp = false;
        previousCount = count;
        previousId = id;
        if (!tracking && action != 0) return null;
        return relevant(new Frame(action, count, id, last < 0 ? Float.NaN : xs[last],
                last < 0 ? Float.NaN : ys[last]));
    }

    /** Cùng điều kiện "trong vùng cảm biến" mà dịch vụ dùng, để hai bên không lệch nhau. */
    private Frame relevant(Frame f) {
        boolean near = TouchTrigger.near(f);
        if (!tracking && !(near && f.action == 0)) return null;
        tracking = near;
        return f;
    }

    /** Lùi từ end qua các ký tự trắng (hoặc khác trắng), trả về chỗ dừng. */
    private static int back(String s, int end, boolean blank) {
        while (end > 0 && (s.charAt(end - 1) <= ' ') == blank) end--;
        return end;
    }

    private static boolean is(String s, int from, int to, String want) {
        return to - from == want.length() && s.startsWith(want, from);
    }
}
