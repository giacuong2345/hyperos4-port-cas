package org.cas.audio;

import android.media.AudioSystem;
import android.util.Log;

/**
 * Báo cho DSP biết dùng mức chỉnh âm nào của bộ Harman Kardon Mi 10S, theo mức giảm âm thật của loa ngoài.
 * Mi 10S có chín mức; mức cho âm lượng nhỏ nâng tiếng rất nhiều nên chỉ chọn khi phần giảm âm đủ bù.
 * Chạy bằng app_process do cas_speaker.rc mở, build lại bằng build.sh.
 */
public final class SpeakerStep {
    private static final int SPEAKER = 2;
    private static final int STREAMS = 12;
    /** Hệ thống, chuông, nhạc, báo thức, thông báo: luồng có thể phát bất cứ lúc nào. */
    private static final int[] IDLE = {1, 2, 3, 4, 5};
    /** Nấc 15 là mức thường. */
    private static final int SAFE = 15;
    /** Mức nâng lớn nhất (dB) của nấc 14, 13, ... 7. Nấc 8 là mức thường nên không bao giờ được chọn. */
    private static final float[] BOOST = {2.7f, 6.4f, 10.9f, 16.1f, 22.4f, 25.7f, 29.3f, 29.3f};

    private SpeakerStep() {
    }

    /** Mức giảm âm (dB, số dương) của một luồng trên loa ngoài; không chắc thì coi như không giảm. */
    private static float cut(int stream) {
        float db = AudioSystem.getStreamVolumeDB(stream, AudioSystem.getStreamVolumeIndex(stream, SPEAKER), SPEAKER);
        return Float.isNaN(db) || db > 0 ? 0 : -db;
    }

    static int step(float cut) {
        int k = 0;
        while (k < BOOST.length && BOOST[k] <= cut) k++;
        return SAFE - k;
    }

    public static void main(String[] args) throws InterruptedException {
        int last = -1, age = 0, active = 0, tick = 0;
        while (true) {
            if (active == 0 || ++tick >= 3) {
                // hỏi lại luồng nào đang phát thưa hơn vì chỉ âm lượng mới cần theo sát
                active = tick = 0;
                for (int s = 0; s < STREAMS; s++) if (AudioSystem.isStreamActive(s, 0)) active |= 1 << s;
            }
            float cut = Float.MAX_VALUE;
            if (active == 0) {
                for (int s : IDLE) cut = Math.min(cut, cut(s));
            } else {
                for (int s = 0; s < STREAMS; s++) if ((active & 1 << s) != 0) cut = Math.min(cut, cut(s));
            }
            int step = step(cut);
            // gửi lại định kỳ phòng khi dịch vụ âm thanh vừa khởi động lại
            if (step != last || ++age >= 30) {
                AudioSystem.setParameters("volume_change=" + step + ";flags=8");
                if (step != last) Log.i("cas_loa", "giam am " + cut + " dB, nac " + step);
                last = step;
                age = 0;
            }
            Thread.sleep(active == 0 ? 1000 : 120);
        }
    }
}
