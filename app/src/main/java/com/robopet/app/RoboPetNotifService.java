```java
package com.robopet.app;

import android.app.Notification;
import android.content.SharedPreferences;
import android.os.Bundle;
import android.service.notification.NotificationListenerService;
import android.service.notification.StatusBarNotification;

public class RoboPetNotifService extends NotificationListenerService {

    private String lastHash = "";
    private long lastPostMs = 0;

    @Override
    public void onNotificationPosted(StatusBarNotification sbn) {
        if (sbn == null) return;
        String pkg = sbn.getPackageName();
        if (pkg == null || pkg.equals(getPackageName())) return;

        SharedPreferences prefs = getSharedPreferences("robopet_native", MODE_PRIVATE);
        if (!prefs.getBoolean("vip_enabled", true)) return;

        String appLabel = mapPackageToLabel(pkg);
        if (appLabel == null) return;

        String allowedApps = prefs.getString("vip_apps", "kakao,insta,call,msg");
        if (!isAppAllowed(pkg, allowedApps)) return;

        Notification notif = sbn.getNotification();
        if (notif == null || notif.extras == null) return;

        Bundle ex = notif.extras;
        CharSequence titleCs = ex.getCharSequence(Notification.EXTRA_TITLE);
        CharSequence textCs  = ex.getCharSequence(Notification.EXTRA_TEXT);
        if (textCs == null) textCs = ex.getCharSequence(Notification.EXTRA_BIG_TEXT);

        String sender = titleCs != null ? titleCs.toString().trim() : appLabel;
        String body   = textCs != null ? textCs.toString().trim() : "";
        if (sender.isEmpty() && body.isEmpty()) return;

        String kwCsv = prefs.getString("vip_keywords", "").trim();
        if (!kwCsv.isEmpty()) {
            boolean matched = false;
            String combined = (sender + " " + body).toLowerCase();
            for (String kw : kwCsv.split(",")) {
                String k = kw.trim().toLowerCase();
                if (!k.isEmpty() && combined.contains(k)) {
                    matched = true;
                    break;
                }
            }
            if (!matched) return;
        }

        String cleanApp    = sanitize(appLabel, 12);
        String cleanSender = sanitize(sender, 18);
        String cleanBody   = sanitize(body.isEmpty() ? "새 알림이 도착했습니다" : body, 48);

        String hash = cleanApp + "|" + cleanSender + "|" + cleanBody;
        long now = System.currentTimeMillis();
        if (hash.equals(lastHash) && (now - lastPostMs) < 2500L) return;
        lastHash = hash;
        lastPostMs = now;

        MainActivity.forwardNotificationToKeychain(cleanApp, cleanSender, cleanBody);
    }

    private String mapPackageToLabel(String pkg) {
        String p = pkg.toLowerCase();
        if (p.contains("kakao.talk")) return "카톡";
        if (p.contains("instagram")) return "인스타";
        if (p.contains("incallui") || p.contains("dialer") || p.contains("telecom")) return "전화";
        if (p.contains("messaging") || p.contains("mms")) return "문자";
        return null;
    }

    private boolean isAppAllowed(String pkg, String csv) {
        String p = pkg.toLowerCase();
        String c = csv.toLowerCase();
        if (p.contains("kakao.talk") && c.contains("kakao")) return true;
        if (p.contains("instagram") && c.contains("insta")) return true;
        if ((p.contains("incallui") || p.contains("dialer") || p.contains("telecom")) && c.contains("call")) return true;
        if ((p.contains("messaging") || p.contains("mms")) && c.contains("msg")) return true;
        return false;
    }

    private String sanitize(String s, int maxLen) {
        String out = s.replace("|", " ").replace("\n", " ").replace("\r", " ").trim();
        if (out.length() > maxLen) out = out.substring(0, maxLen);
        return out;
    }
}
```
