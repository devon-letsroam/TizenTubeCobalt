package org.chromium.content_public.browser;
public interface WebContents {
 org.chromium.url.GURL getLastCommittedUrl();
 void evaluateJavaScript(String script, JavaScriptCallback cb);
}
