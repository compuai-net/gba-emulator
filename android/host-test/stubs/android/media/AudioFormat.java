package android.media;
public class AudioFormat {
    public static final int CHANNEL_OUT_MONO = 4;
    public static final int ENCODING_PCM_16BIT = 2;
    public int sampleRate;
    public static class Builder {
        private final AudioFormat f = new AudioFormat();
        public Builder setSampleRate(int r) { f.sampleRate = r; return this; }
        public Builder setChannelMask(int m) { return this; }
        public Builder setEncoding(int e) { return this; }
        public AudioFormat build() { return f; }
    }
}
