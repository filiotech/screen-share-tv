# The native library looks these up by name with JNI.
-keep class com.filiotech.screenshare.NativeBridge {
    public static *** *(...);
    native <methods>;
}
