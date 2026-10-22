package qzx.hlp;

import android.content.Context;
import android.content.SharedPreferences;
import android.os.Bundle;
import android.util.Base64;

import org.json.JSONArray;
import org.json.JSONObject;

import java.security.SecureRandom;
import java.util.ArrayList;
import java.util.Random;

// Port of com.fuck.iab util.kt.
public final class Util {
    private Util() {}

    private static final Random RND = new Random();
    private static final SecureRandom SECURE = new SecureRandom();

    private static String digits(int length) {
        StringBuilder sb = new StringBuilder(length);
        for (int i = 0; i < length; i++) sb.append(RND.nextInt(10));
        return sb.toString();
    }

    public static String randomOrderId() {
        return Strings.GPA_() + digits(4) + "-" + digits(4) + "-" + digits(4) + "-"
                + digits(4) + "-" + digits(5);
    }

    public static String randomPurchaseToken() {
        StringBuilder sb = new StringBuilder(500);
        for (int i = 0; i < 500; i++) sb.append((char) ('a' + RND.nextInt(26)));
        return sb.toString();
    }

    private static String randomToken() {
        byte[] bytes = new byte[64];
        SECURE.nextBytes(bytes);
        return Base64.encodeToString(bytes, Base64.NO_WRAP);
    }

    public static String randomSignature() {
        byte[] bytes = new byte[256];
        SECURE.nextBytes(bytes);
        return Base64.encodeToString(bytes, Base64.NO_WRAP);
    }

    public static ArrayList<String> createDetailsList(Bundle bundle, String type) {
        ArrayList<String> ids = bundle == null
                ? null : bundle.getStringArrayList(Strings.ITEM_ID_LIST());
        if (ids == null) return new ArrayList<>();

        ArrayList<String> result = new ArrayList<>();
        for (String id : ids) {
            try {
                JSONObject json = new JSONObject();
                json.put(Strings.productId(), id);
                json.put(Strings.type(), type);
                json.put(Strings.price(), Strings.zero_dollars());
                json.put(Strings.title(), id);
                json.put(Strings.name(), id);

                JSONArray localizedIn = new JSONArray();
                localizedIn.put(Strings.de_DE());
                localizedIn.put(Strings.en_AU());
                localizedIn.put(Strings.en_CA());
                localizedIn.put(Strings.en_GB());
                localizedIn.put(Strings.en_IN());
                localizedIn.put(Strings.en_SG());
                localizedIn.put(Strings.en_US());
                localizedIn.put(Strings.en_ZA());
                localizedIn.put(Strings.fr_CA());
                localizedIn.put(Strings.fr_FR());
                localizedIn.put(Strings.ja_JP());
                localizedIn.put(Strings.ko_KR());
                localizedIn.put(Strings.zh_CN());
                localizedIn.put(Strings.zh_HK());
                localizedIn.put(Strings.zh_TW());
                json.put(Strings.localizedIn(), localizedIn);

                json.put(Strings.description(), id);
                json.put(Strings.price_amount_micros(), 0);
                json.put(Strings.price_currency_code(), Strings.USD());
                json.put(Strings.skuDetailsToken(), randomToken());

                if (Strings.subs().equals(type)) {
                    JSONObject pricingPhase = new JSONObject();
                    pricingPhase.put(Strings.priceAmountMicros(), 0);
                    pricingPhase.put(Strings.priceCurrencyCode(), Strings.USD());
                    pricingPhase.put(Strings.formattedPrice(), Strings.zero_dollars());
                    pricingPhase.put(Strings.billingPeriod(), Strings.P1M());
                    pricingPhase.put(Strings.recurrenceMode(), 1);

                    JSONObject offer = new JSONObject();
                    offer.put(Strings.offerIdToken(), randomToken());
                    offer.put(Strings.basePlanId(), id);
                    offer.put(Strings.offerId(), id);
                    offer.put(Strings.pricingPhases(), new JSONArray().put(pricingPhase));
                    offer.put(Strings.offerTags(), new JSONArray());

                    json.put(Strings.subscriptionOfferDetails(),
                            new JSONArray().put(offer));
                } else {
                    JSONObject offer = new JSONObject();
                    offer.put(Strings.offerIdToken(), randomToken());
                    offer.put(Strings.priceAmountMicros(), 0);
                    offer.put(Strings.priceCurrencyCode(), Strings.USD());
                    offer.put(Strings.formattedPrice(), Strings.zero_dollars());
                    json.put(Strings.oneTimePurchaseOfferDetails(), offer);
                }

                result.add(json.toString());
            } catch (Exception ignored) {
            }
        }
        return result;
    }

    public static void removeFromPrefs(Context app, String purchaseToken) {
        if (app == null || purchaseToken == null) return;
        SharedPreferences prefs =
                app.getSharedPreferences(Strings.fuck_iab(), Context.MODE_PRIVATE);
        if (prefs.contains(purchaseToken)) {
            prefs.edit().remove(purchaseToken).apply();
        }
    }
}
