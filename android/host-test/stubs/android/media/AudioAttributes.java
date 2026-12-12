package android.media;
public class AudioAttributes {
    public static final int USAGE_GAME = 0x1000;
    public static final int CONTENT_TYPE_SONIFICATION = 0x2;
    public static class Builder {
        public Builder setUsage(int u) { return this; }
        public Builder setContentType(int c) { return this; }
        public AudioAttributes build() { return new AudioAttributes(); }
    }
}
