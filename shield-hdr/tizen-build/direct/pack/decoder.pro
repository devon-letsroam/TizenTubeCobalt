# The provider is named in the manifest. Tegra's JNI exports use these method names.
-keep class app.hdrtube.yt.ShieldDecoderProvider { public <init>(); public *; }
-keep,includedescriptorclasses,allowoptimization class app.hdrtube.decoder.TegraVp9 { native <methods>; }
-keepclassmembers class * extends android.os.Binder {
    protected boolean onTransact(int,android.os.Parcel,android.os.Parcel,int);
}

# Resource lookup and reflective interpreter entry points.
-keepnames class okhttp3.internal.publicsuffix.PublicSuffixDatabase
-keep class org.mozilla.javascript.jdk18.** { *; }
-keep class org.mozilla.javascript.Interpreter { *; }
-keep class org.mozilla.javascript.regexp.RegExpImpl { *; }
-keepnames class org.mozilla.javascript.**
-keepclassmembers class org.mozilla.javascript.** { public *** js*(...); }
-keepattributes *Annotation*,Signature,InnerClasses,EnclosingMethod
-keepclassmembers,allowoptimization enum * { public static **[] values(); public static ** valueOf(java.lang.String); }

# Avoid collisions with the host's own Kotlin runtime.
-repackageclasses 'app.hdrtube.bundle'
-allowaccessmodification

# Optional desktop-only JavaBean mapper, provider adapters and annotations.
-dontwarn java.beans.BeanDescriptor
-dontwarn java.beans.BeanInfo
-dontwarn java.beans.IntrospectionException
-dontwarn java.beans.Introspector
-dontwarn java.beans.PropertyDescriptor
-dontwarn javax.annotation.**
-dontwarn org.jetbrains.annotations.**
-dontwarn org.codehaus.mojo.animal_sniffer.*
-dontwarn okhttp3.internal.platform.**
-dontwarn org.conscrypt.**
-dontwarn org.bouncycastle.**
-dontwarn org.openjsse.**
-dontwarn com.google.re2j.**
