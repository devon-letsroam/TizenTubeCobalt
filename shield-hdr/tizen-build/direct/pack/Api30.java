package app.hdrtube.platform;

import java.io.UnsupportedEncodingException;
import java.math.BigInteger;
import java.net.URLDecoder;
import java.nio.charset.Charset;

/** Android 11 equivalents for two post-API-30 calls in the decoder's libraries. */
public final class Api30 {
    private Api30() {}

    public static int intValueExact(BigInteger value) {
        // BigInteger.bitLength excludes the sign bit, including for MIN_VALUE.
        if (value.bitLength() > 31) throw new ArithmeticException("BigInteger out of int range");
        return value.intValue();
    }

    public static String decode(String value, Charset charset) {
        try {
            return URLDecoder.decode(value, charset.name());
        } catch (UnsupportedEncodingException impossible) {
            throw new AssertionError(impossible);
        }
    }
}
