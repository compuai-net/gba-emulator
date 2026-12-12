package android.media;
public class AudioTrack {
    public static final int MODE_STREAM = 1;
    public int writes; public long samplesWritten; public boolean playing, released;
    public int rate;
    public AudioTrack(AudioAttributes a, AudioFormat f, int bufSize, int mode, int session) { rate = f.sampleRate; }
    public static int getMinBufferSize(int rate, int channelMask, int encoding) { return 4096; }
    public void play() { playing = true; }
    public void stop() {}
    public void release() { released = true; }
    public int write(short[] audioData, int offsetInShorts, int sizeInShorts) {
        writes++;
        for (int i = 0; i < sizeInShorts; i++) samplesWritten += audioData[offsetInShorts + i];
        return sizeInShorts;
    }
}
