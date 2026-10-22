package qzx.hlp;

// GENERATED from str.kt by helper/gen-strings.ps1 -- do not edit by hand.
public final class Strings {
    private Strings() {}

    private static String dec(int[] arr, int key) {
        StringBuilder sb = new StringBuilder(arr.length);
        for (int n : arr) sb.append((char) (n ^ key));
        return sb.toString();
    }

    public static String type() {
        return dec(new int[] {
            72, 69, 76, 89,
        }, 60);
    }

    public static String orderId() {
        return dec(new int[] {
            247, 234, 252, 253, 234, 209, 252,
        }, 152);
    }

    public static String packageName() {
        return dec(new int[] {
            241, 224, 226, 234, 224, 230, 228, 207, 224, 236, 228,
        }, 129);
    }

    public static String productId() {
        return dec(new int[] {
            163, 161, 188, 183, 166, 176, 167, 154, 183,
        }, 211);
    }

    public static String purchaseTime() {
        return dec(new int[] {
            212, 209, 214, 199, 204, 197, 215, 193, 240, 205, 201, 193,
        }, 164);
    }

    public static String purchaseState() {
        return dec(new int[] {
            139, 142, 137, 152, 147, 154, 136, 158, 168, 143, 154, 143, 158,
        }, 251);
    }

    public static String developerPayload() {
        return dec(new int[] {
            253, 252, 239, 252, 245, 246, 233, 252, 235, 201, 248, 224, 245, 246, 248, 253,
        }, 153);
    }

    public static String purchaseToken() {
        return dec(new int[] {
            220, 217, 222, 207, 196, 205, 223, 201, 248, 195, 199, 201, 194,
        }, 172);
    }

    public static String RESPONSE_CODE() {
        return dec(new int[] {
            234, 253, 235, 232, 247, 246, 235, 253, 231, 251, 247, 252, 253,
        }, 184);
    }

    public static String INAPP_PURCHASE_DATA() {
        return dec(new int[] {
            68, 67, 76, 93, 93, 82, 93, 88, 95, 78, 69, 76, 94, 72, 82, 73, 76, 89, 76,
        }, 13);
    }

    public static String INAPP_DATA_SIGNATURE() {
        return dec(new int[] {
            200, 207, 192, 209, 209, 222, 197, 192, 213, 192, 222, 210, 200, 198, 207, 192, 213, 212, 211, 196,
        }, 129);
    }

    public static String dexkit() {
        return dec(new int[] {
            224, 225, 252, 239, 237, 240,
        }, 132);
    }

    public static String android_app_Application() {
        return dec(new int[] {
            219, 212, 222, 200, 213, 211, 222, 148, 219, 202, 202, 148, 251, 202, 202, 214, 211, 217, 219, 206,
            211, 213, 212,
        }, 186);
    }

    public static String onCreate() {
        return dec(new int[] {
            33, 32, 13, 60, 43, 47, 58, 43,
        }, 78);
    }

    public static String android_content_ServiceConnection() {
        return dec(new int[] {
            96, 111, 101, 115, 110, 104, 101, 47, 98, 110, 111, 117, 100, 111, 117, 47, 82, 100, 115, 119,
            104, 98, 100, 66, 110, 111, 111, 100, 98, 117, 104, 110, 111,
        }, 1);
    }

    public static String onServiceConnected() {
        return dec(new int[] {
            123, 122, 71, 113, 102, 98, 125, 119, 113, 87, 123, 122, 122, 113, 119, 96, 113, 112,
        }, 20);
    }

    public static String com_farsitel_bazaar() {
        return dec(new int[] {
            140, 128, 130, 193, 137, 142, 157, 156, 134, 155, 138, 131, 193, 141, 142, 149, 142, 142, 157,
        }, 239);
    }

    public static String com_android_vending_billing_IInAppBillingService() {
        return dec(new int[] {
            156, 144, 146, 209, 158, 145, 155, 141, 144, 150, 155, 209, 137, 154, 145, 155, 150, 145, 152, 209,
            157, 150, 147, 147, 150, 145, 152, 209, 182, 182, 145, 190, 143, 143, 189, 150, 147, 147, 150, 145,
            152, 172, 154, 141, 137, 150, 156, 154,
        }, 255);
    }

    public static String com_fuck_iab() {
        return dec(new int[] {
            88, 84, 86, 21, 93, 78, 88, 80, 21, 82, 90, 89,
        }, 59);
    }

    public static String com_fuck_iab_FakeBillingActivity() {
        return dec(new int[] {
            203, 199, 197, 134, 206, 221, 203, 195, 134, 193, 201, 202, 134, 238, 201, 195, 205, 234, 193, 196,
            196, 193, 198, 207, 233, 203, 220, 193, 222, 193, 220, 209,
        }, 168);
    }

    public static String BUY_INTENT() {
        return dec(new int[] {
            91, 76, 64, 70, 80, 87, 77, 92, 87, 77,
        }, 25);
    }

    public static String INTENT_V2_SUPPORT() {
        return dec(new int[] {
            61, 58, 32, 49, 58, 32, 43, 34, 70, 43, 39, 33, 36, 36, 59, 38, 32,
        }, 116);
    }

    public static String INTENT_V3_SUPPORT() {
        return dec(new int[] {
            87, 80, 74, 91, 80, 74, 65, 72, 45, 65, 77, 75, 78, 78, 81, 76, 74,
        }, 30);
    }

    public static String boolean_() {
        return dec(new int[] {
            40, 37, 37, 38, 47, 43, 36,
        }, 74);
    }

    public static String Purchase_verification_failed() {
        return dec(new int[] {
            97, 68, 67, 82, 89, 80, 66, 84, 17, 71, 84, 67, 88, 87, 88, 82, 80, 69, 88, 94,
            95, 17, 87, 80, 88, 93, 84, 85,
        }, 49);
    }

    public static String getInstance() {
        return dec(new int[] {
            97, 99, 114, 79, 104, 117, 114, 103, 104, 101, 99,
        }, 6);
    }

    public static String ir_cafebazaar_poolakey_security_PurchaseVerifier() {
        return dec(new int[] {
            254, 229, 185, 244, 246, 241, 242, 245, 246, 237, 246, 246, 229, 185, 231, 248, 248, 251, 246, 252,
            242, 238, 185, 228, 242, 244, 226, 229, 254, 227, 238, 185, 199, 226, 229, 244, 255, 246, 228, 242,
            193, 242, 229, 254, 241, 254, 242, 229,
        }, 151);
    }

    public static String verify() {
        return dec(new int[] {
            27, 8, 31, 4, 11, 20,
        }, 109);
    }

    public static String DETAILS_LIST() {
        return dec(new int[] {
            165, 164, 181, 160, 168, 173, 178, 190, 173, 168, 178, 181,
        }, 225);
    }

    public static String com_android_vending() {
        return dec(new int[] {
            193, 205, 207, 140, 195, 204, 198, 208, 205, 203, 198, 140, 212, 199, 204, 198, 203, 204, 197,
        }, 162);
    }

    public static String com_google_android_finsky_billing_iab_InAppBillingService() {
        return dec(new int[] {
            180, 184, 186, 249, 176, 184, 184, 176, 187, 178, 249, 182, 185, 179, 165, 184, 190, 179, 249, 177,
            190, 185, 164, 188, 174, 249, 181, 190, 187, 187, 190, 185, 176, 249, 190, 182, 181, 249, 158, 185,
            150, 167, 167, 149, 190, 187, 187, 190, 185, 176, 132, 178, 165, 161, 190, 180, 178,
        }, 215);
    }

    public static String com_farsitel_bazaar_inappbilling_service_InAppBillingService() {
        return dec(new int[] {
            176, 188, 190, 253, 181, 178, 161, 160, 186, 167, 182, 191, 253, 177, 178, 169, 178, 178, 161, 253,
            186, 189, 178, 163, 163, 177, 186, 191, 191, 186, 189, 180, 253, 160, 182, 161, 165, 186, 176, 182,
            253, 154, 189, 146, 163, 163, 145, 186, 191, 191, 186, 189, 180, 128, 182, 161, 165, 186, 176, 182,
        }, 211);
    }

    public static String INAPP_PURCHASE_ITEM_LIST() {
        return dec(new int[] {
            89, 94, 81, 64, 64, 79, 64, 69, 66, 83, 88, 81, 67, 85, 79, 89, 68, 85, 93, 79,
            92, 89, 67, 68,
        }, 16);
    }

    public static String INAPP_PURCHASE_DATA_LIST() {
        return dec(new int[] {
            222, 217, 214, 199, 199, 200, 199, 194, 197, 212, 223, 214, 196, 210, 200, 211, 214, 195, 214, 200,
            219, 222, 196, 195,
        }, 151);
    }

    public static String INAPP_DATA_SIGNATURE_LIST() {
        return dec(new int[] {
            240, 247, 248, 233, 233, 230, 253, 248, 237, 248, 230, 234, 240, 254, 247, 248, 237, 236, 235, 252,
            230, 245, 240, 234, 237,
        }, 185);
    }

    public static String DEBUG_MESSAGE() {
        return dec(new int[] {
            120, 121, 126, 105, 123, 99, 113, 121, 111, 111, 125, 123, 121,
        }, 60);
    }

    public static String ITEM_ID_LIST() {
        return dec(new int[] {
            114, 111, 126, 118, 100, 114, 127, 100, 119, 114, 104, 111,
        }, 59);
    }

    public static String inapp() {
        return dec(new int[] {
            190, 185, 182, 167, 167,
        }, 215);
    }

    public static String price() {
        return dec(new int[] {
            85, 87, 76, 70, 64,
        }, 37);
    }

    public static String zero_dollars() {
        return dec(new int[] {
            255, 239, 235,
        }, 207);
    }

    public static String title() {
        return dec(new int[] {
            81, 76, 81, 73, 64,
        }, 37);
    }

    public static String name() {
        return dec(new int[] {
            153, 150, 154, 146,
        }, 247);
    }

    public static String localizedIn() {
        return dec(new int[] {
            11, 8, 4, 6, 11, 14, 29, 2, 3, 46, 9,
        }, 103);
    }

    public static String description() {
        return dec(new int[] {
            233, 232, 254, 238, 255, 228, 253, 249, 228, 226, 227,
        }, 141);
    }

    public static String price_amount_micros() {
        return dec(new int[] {
            5, 7, 28, 22, 16, 42, 20, 24, 26, 0, 27, 1, 42, 24, 28, 22, 7, 26, 6,
        }, 117);
    }

    public static String price_currency_code() {
        return dec(new int[] {
            64, 66, 89, 83, 85, 111, 83, 69, 66, 66, 85, 94, 83, 73, 111, 83, 95, 84, 85,
        }, 48);
    }

    public static String USD() {
        return dec(new int[] {
            144, 150, 129,
        }, 197);
    }

    public static String skuDetailsToken() {
        return dec(new int[] {
            214, 206, 208, 225, 192, 209, 196, 204, 201, 214, 241, 202, 206, 192, 203,
        }, 165);
    }

    public static String oneTimePurchaseOfferDetails() {
        return dec(new int[] {
            73, 72, 67, 114, 79, 75, 67, 118, 83, 84, 69, 78, 71, 85, 67, 105, 64, 64, 67, 84,
            98, 67, 82, 71, 79, 74, 85,
        }, 38);
    }

    public static String offerIdToken() {
        return dec(new int[] {
            77, 68, 68, 71, 80, 107, 70, 118, 77, 73, 71, 76,
        }, 34);
    }

    public static String priceAmountMicros() {
        return dec(new int[] {
            76, 78, 85, 95, 89, 125, 81, 83, 73, 82, 72, 113, 85, 95, 78, 83, 79,
        }, 60);
    }

    public static String priceCurrencyCode() {
        return dec(new int[] {
            216, 218, 193, 203, 205, 235, 221, 218, 218, 205, 198, 203, 209, 235, 199, 204, 205,
        }, 168);
    }

    public static String formattedPrice() {
        return dec(new int[] {
            239, 230, 251, 228, 232, 253, 253, 236, 237, 217, 251, 224, 234, 236,
        }, 137);
    }

    public static String de_DE() {
        return dec(new int[] {
            178, 179, 137, 146, 147,
        }, 214);
    }

    public static String en_AU() {
        return dec(new int[] {
            247, 252, 205, 211, 199,
        }, 146);
    }

    public static String en_CA() {
        return dec(new int[] {
            122, 113, 64, 92, 94,
        }, 31);
    }

    public static String en_GB() {
        return dec(new int[] {
            54, 61, 12, 20, 17,
        }, 83);
    }

    public static String en_IN() {
        return dec(new int[] {
            187, 176, 129, 151, 144,
        }, 222);
    }

    public static String en_SG() {
        return dec(new int[] {
            208, 219, 234, 230, 242,
        }, 181);
    }

    public static String en_US() {
        return dec(new int[] {
            245, 254, 207, 197, 195,
        }, 144);
    }

    public static String en_ZA() {
        return dec(new int[] {
            128, 139, 186, 191, 164,
        }, 229);
    }

    public static String fr_CA() {
        return dec(new int[] {
            228, 240, 221, 193, 195,
        }, 130);
    }

    public static String fr_FR() {
        return dec(new int[] {
            81, 69, 104, 113, 101,
        }, 55);
    }

    public static String ja_JP() {
        return dec(new int[] {
            68, 79, 113, 100, 126,
        }, 46);
    }

    public static String ko_KR() {
        return dec(new int[] {
            198, 194, 242, 230, 255,
        }, 173);
    }

    public static String zh_CN() {
        return dec(new int[] {
            166, 180, 131, 159, 146,
        }, 220);
    }

    public static String zh_HK() {
        return dec(new int[] {
            41, 59, 12, 27, 24,
        }, 83);
    }

    public static String zh_TW() {
        return dec(new int[] {
            51, 33, 22, 29, 30,
        }, 73);
    }

    public static String autoRenewing() {
        return dec(new int[] {
            104, 124, 125, 102, 91, 108, 103, 108, 126, 96, 103, 110,
        }, 9);
    }

    public static String acknowledged() {
        return dec(new int[] {
            255, 253, 245, 240, 241, 233, 242, 251, 250, 249, 251, 250,
        }, 158);
    }

    public static String quantity() {
        return dec(new int[] {
            149, 145, 133, 138, 144, 141, 144, 157,
        }, 228);
    }

    public static String signature() {
        return dec(new int[] {
            72, 82, 92, 85, 90, 79, 78, 73, 94,
        }, 59);
    }

    public static String fuck_iab() {
        return dec(new int[] {
            160, 179, 165, 173, 232, 175, 167, 164,
        }, 198);
    }

    public static String data() {
        return dec(new int[] {
            21, 16, 5, 16,
        }, 113);
    }

    public static String GPA_() {
        return dec(new int[] {
            144, 135, 150, 249,
        }, 215);
    }

    public static String Purchase_Successful() {
        return dec(new int[] {
            69, 96, 103, 118, 125, 116, 102, 112, 53, 70, 96, 118, 118, 112, 102, 102, 115, 96, 121, 52,
        }, 21);
    }

    public static String ir_mservices_market() {
        return dec(new int[] {
            87, 76, 16, 83, 77, 91, 76, 72, 87, 93, 91, 77, 16, 83, 95, 76, 85, 91, 74,
        }, 62);
    }

    public static String ir_mservices_market_service_InAppBillingService() {
        return dec(new int[] {
            60, 39, 123, 56, 38, 48, 39, 35, 60, 54, 48, 38, 123, 56, 52, 39, 62, 48, 33, 123,
            38, 48, 39, 35, 60, 54, 48, 123, 28, 59, 20, 37, 37, 23, 60, 57, 57, 60, 59, 50,
            6, 48, 39, 35, 60, 54, 48,
        }, 85);
    }

    public static String subscriptionOfferDetails() {
        return dec(new int[] {
            222, 216, 207, 222, 206, 223, 196, 221, 217, 196, 194, 195, 226, 203, 203, 200, 223, 233, 200, 217,
            204, 196, 193, 222,
        }, 173);
    }

    public static String basePlanId() {
        return dec(new int[] {
            142, 141, 159, 137, 188, 128, 141, 130, 165, 136,
        }, 236);
    }

    public static String offerId() {
        return dec(new int[] {
            110, 103, 103, 100, 115, 72, 101,
        }, 1);
    }

    public static String pricingPhases() {
        return dec(new int[] {
            87, 85, 78, 68, 78, 73, 64, 119, 79, 70, 84, 66, 84,
        }, 39);
    }

    public static String billingPeriod() {
        return dec(new int[] {
            197, 206, 203, 203, 206, 201, 192, 247, 194, 213, 206, 200, 195,
        }, 167);
    }

    public static String recurrenceMode() {
        return dec(new int[] {
            249, 238, 232, 254, 249, 249, 238, 229, 232, 238, 198, 228, 239, 238,
        }, 139);
    }

    public static String offerTags() {
        return dec(new int[] {
            43, 34, 34, 33, 54, 16, 37, 35, 55,
        }, 68);
    }

    public static String P1M() {
        return dec(new int[] {
            5, 100, 24,
        }, 85);
    }

    public static String subs() {
        return dec(new int[] {
            161, 167, 176, 161,
        }, 210);
    }

    public static String Base64_decoding_failed() {
        return dec(new int[] {
            27, 56, 42, 60, 111, 109, 121, 61, 60, 58, 54, 61, 48, 55, 62, 121, 63, 56, 48, 53,
            60, 61,
        }, 89);
    }

    public static String nativehook() {
        return dec(new int[] {
            51, 60, 41, 52, 43, 56, 53, 50, 50, 54,
        }, 93);
    }

    public static String assets_scripts_() {
        return dec(new int[] {
            52, 38, 38, 48, 33, 38, 122, 38, 54, 39, 60, 37, 33, 38, 122,
        }, 85);
    }

    public static String _js() {
        return dec(new int[] {
            75, 15, 22,
        }, 101);
    }

    public static String global() {
        return dec(new int[] {
            186, 177, 178, 191, 188, 177,
        }, 221);
    }

    public static String Not_connected_to_framework() {
        return dec(new int[] {
            121, 88, 67, 23, 84, 88, 89, 89, 82, 84, 67, 82, 83, 23, 67, 88, 23, 81, 69, 86,
            90, 82, 64, 88, 69, 92,
        }, 55);
    }

    public static String user_script_js() {
        return dec(new int[] {
            235, 237, 251, 236, 193, 237, 253, 236, 247, 238, 234, 176, 244, 237,
        }, 158);
    }

    public static String Script_saved() {
        return dec(new int[] {
            216, 232, 249, 226, 251, 255, 171, 248, 234, 253, 238, 239,
        }, 139);
    }

    public static String Error__() {
        return dec(new int[] {
            38, 17, 17, 12, 17, 89, 67,
        }, 99);
    }

    public static String su() {
        return dec(new int[] {
            37, 35,
        }, 86);
    }

    public static String _c() {
        return dec(new int[] {
            67, 13,
        }, 110);
    }

    public static String logcat() {
        return dec(new int[] {
            131, 128, 136, 140, 142, 155,
        }, 239);
    }

    public static String _v() {
        return dec(new int[] {
            98, 57,
        }, 79);
    }

    public static String tag() {
        return dec(new int[] {
            176, 165, 163,
        }, 196);
    }

    public static String _s() {
        return dec(new int[] {
            156, 194,
        }, 177);
    }

    public static String FKIAB_V() {
        return dec(new int[] {
            29, 16, 18, 26, 25, 97, 13,
        }, 91);
    }

    public static String FRIDA_V() {
        return dec(new int[] {
            107, 127, 100, 105, 108, 23, 123,
        }, 45);
    }

    public static String __A_Z__() {
        return dec(new int[] {
            217, 220, 198, 170, 221, 218, 168,
        }, 135);
    }

    public static String _s_() {
        return dec(new int[] {
            19, 9, 19,
        }, 51);
    }

    public static String Script() {
        return dec(new int[] {
            137, 185, 168, 179, 170, 174,
        }, 218);
    }

    public static String Log() {
        return dec(new int[] {
            111, 76, 68,
        }, 35);
    }

    public static String Error() {
        return dec(new int[] {
            186, 141, 141, 144, 141,
        }, 255);
    }

    public static String APP_SCRIPT_GOES_HERE() {
        return dec(new int[] {
            159, 142, 142, 129, 141, 157, 140, 151, 142, 138, 129, 153, 145, 155, 141, 129, 150, 155, 140, 155,
        }, 222);
    }

    public static String USER_SCRIPT_GOES_HERE() {
        return dec(new int[] {
            50, 52, 34, 53, 56, 52, 36, 53, 46, 55, 51, 56, 32, 40, 34, 52, 56, 47, 34, 53,
            34,
        }, 103);
    }

    public static String script_hint() {
        return dec(new int[] {
            31, 48, 118, 47, 57, 35, 118, 50, 57, 56, 113, 34, 118, 61, 56, 57, 33, 118, 33, 62,
            55, 34, 118, 55, 92, 16, 36, 63, 50, 55, 118, 37, 53, 36, 63, 38, 34, 118, 63, 37,
            122, 118, 47, 57, 35, 118, 53, 55, 56, 92, 63, 49, 56, 57, 36, 51, 118, 34, 62, 63,
            37, 118, 37, 51, 53, 34, 63, 57, 56, 120, 92, 92, 19, 46, 55, 59, 38, 58, 51, 108,
            92, 53, 57, 56, 37, 57, 58, 51, 120, 58, 57, 49, 126, 116, 62, 51, 58, 58, 57, 118,
            33, 57, 36, 58, 50, 119, 116, 127, 109,
        }, 86);
    }

    public static String java_lang_Boolean() {
        return dec(new int[] {
            67, 72, 95, 72, 7, 69, 72, 71, 78, 7, 107, 70, 70, 69, 76, 72, 71,
        }, 41);
    }

    public static String java_lang_Exception() {
        return dec(new int[] {
            96, 107, 124, 107, 36, 102, 107, 100, 109, 36, 79, 114, 105, 111, 122, 126, 99, 101, 100,
        }, 10);
    }

    public static String getError() {
        return dec(new int[] {
            86, 84, 69, 116, 67, 67, 94, 67,
        }, 49);
    }

    public static String com_ea_nimble_mtx_googleplay_GooglePlayTransaction() {
        return dec(new int[] {
            134, 138, 136, 203, 128, 132, 203, 139, 140, 136, 135, 137, 128, 203, 136, 145, 157, 203, 130, 138,
            138, 130, 137, 128, 149, 137, 132, 156, 203, 162, 138, 138, 130, 137, 128, 181, 137, 132, 156, 177,
            151, 132, 139, 150, 132, 134, 145, 140, 138, 139,
        }, 229);
    }

    public static String getConfigValueAsString() {
        return dec(new int[] {
            64, 66, 83, 100, 72, 73, 65, 78, 64, 113, 70, 75, 82, 66, 102, 84, 116, 83, 85, 78,
            73, 64,
        }, 39);
    }

    public static String java_lang_String() {
        return dec(new int[] {
            230, 237, 250, 237, 162, 224, 237, 226, 235, 162, 223, 248, 254, 229, 226, 235,
        }, 140);
    }

    public static String com_ea_nimble_NimbleApplicationConfiguration() {
        return dec(new int[] {
            117, 121, 123, 56, 115, 119, 56, 120, 127, 123, 116, 122, 115, 56, 88, 127, 123, 116, 122, 115,
            87, 102, 102, 122, 127, 117, 119, 98, 127, 121, 120, 85, 121, 120, 112, 127, 113, 99, 100, 119,
            98, 127, 121, 120,
        }, 22);
    }

    public static String _false() {
        return dec(new int[] {
            173, 170, 167, 184, 174,
        }, 203);
    }

    public static String com_ea_nimble_mtx_enableVerification() {
        return dec(new int[] {
            99, 111, 109, 46, 101, 97, 46, 110, 105, 109, 98, 108, 101, 46, 109, 116, 120, 46, 101, 110,
            97, 98, 108, 101, 86, 101, 114, 105, 102, 105, 99, 97, 116, 105, 111, 110,
        }, 0);
    }

    public static String com_ea_nimble_mtx_reportingEnabled() {
        return dec(new int[] {
            44, 32, 34, 97, 42, 46, 97, 33, 38, 34, 45, 35, 42, 97, 34, 59, 55, 97, 61, 42,
            63, 32, 61, 59, 38, 33, 40, 10, 33, 46, 45, 35, 42, 43,
        }, 79);
    }

    public static String success() {
        return dec(new int[] {
            35, 37, 51, 51, 53, 35, 35,
        }, 80);
    }

    public static String _true() {
        return dec(new int[] {
            233, 239, 232, 248,
        }, 157);
    }

    public static String kind() {
        return dec(new int[] {
            181, 183, 176, 186,
        }, 222);
    }

    public static String purchaseTimeMillis() {
        return dec(new int[] {
            166, 163, 164, 181, 190, 183, 165, 179, 130, 191, 187, 179, 155, 191, 186, 186, 191, 165,
        }, 214);
    }

    public static String consumptionState() {
        return dec(new int[] {
            17, 29, 28, 1, 7, 31, 2, 6, 27, 29, 28, 33, 6, 19, 6, 23,
        }, 114);
    }

    public static String purchaseType() {
        return dec(new int[] {
            167, 162, 165, 180, 191, 182, 164, 178, 131, 174, 167, 178,
        }, 215);
    }

    public static String acknowledgementState() {
        return dec(new int[] {
            68, 70, 78, 75, 74, 82, 73, 64, 65, 66, 64, 72, 64, 75, 81, 118, 81, 68, 81, 64,
        }, 37);
    }

    public static String obfuscatedExternalAccountId() {
        return dec(new int[] {
            82, 95, 91, 72, 78, 94, 92, 73, 88, 89, 120, 69, 73, 88, 79, 83, 92, 81, 124, 94,
            94, 82, 72, 83, 73, 116, 89,
        }, 61);
    }

    public static String obfuscatedExternalProfileId() {
        return dec(new int[] {
            88, 85, 81, 66, 68, 84, 86, 67, 82, 83, 114, 79, 67, 82, 69, 89, 86, 91, 103, 69,
            88, 81, 94, 91, 82, 126, 83,
        }, 55);
    }

    public static String regionCode() {
        return dec(new int[] {
            188, 171, 169, 167, 161, 160, 141, 161, 170, 171,
        }, 206);
    }

    public static String productPurchase() {
        return dec(new int[] {
            41, 43, 54, 61, 44, 58, 45, 9, 44, 43, 58, 49, 56, 42, 60,
        }, 89);
    }

    public static String token() {
        return dec(new int[] {
            213, 206, 202, 196, 207,
        }, 161);
    }

    public static String Appsflyer() {
        return dec(new int[] {
            138, 187, 187, 184, 173, 167, 178, 174, 185,
        }, 203);
    }

    public static String didReceivePurchaseRevenueValidationInfo() {
        return dec(new int[] {
            211, 222, 211, 229, 210, 212, 210, 222, 193, 210, 231, 194, 197, 212, 223, 214, 196, 210, 229, 210,
            193, 210, 217, 194, 210, 225, 214, 219, 222, 211, 214, 195, 222, 216, 217, 254, 217, 209, 216,
        }, 183);
    }

    public static String com_unity3d_player_UnityPlayer() {
        return dec(new int[] {
            60, 48, 50, 113, 42, 49, 54, 43, 38, 108, 59, 113, 47, 51, 62, 38, 58, 45, 113, 10,
            49, 54, 43, 38, 15, 51, 62, 38, 58, 45,
        }, 95);
    }

    public static String void_() {
        return dec(new int[] {
            202, 211, 213, 216,
        }, 188);
    }

    public static String UnitySendMessage() {
        return dec(new int[] {
            221, 230, 225, 252, 241, 219, 237, 230, 236, 197, 237, 251, 251, 233, 239, 237,
        }, 136);
    }

    public static String ready() {
        return dec(new int[] {
            93, 74, 78, 75, 86,
        }, 47);
    }

    public static String fkiab() {
        return dec(new int[] {
            3, 14, 12, 4, 7,
        }, 101);
    }

    public static String Connected_to_Xposed_service__() {
        return dec(new int[] {
            83, 127, 126, 126, 117, 115, 100, 117, 116, 48, 100, 127, 48, 72, 96, 127, 99, 117, 116, 48,
            99, 117, 98, 102, 121, 115, 117, 42, 48,
        }, 16);
    }

    public static String Not_connected_to_Xposed_service_() {
        return dec(new int[] {
            14, 47, 52, 96, 35, 47, 46, 46, 37, 35, 52, 37, 36, 96, 52, 47, 96, 24, 48, 47,
            51, 37, 36, 96, 51, 37, 50, 54, 41, 35, 37, 110,
        }, 64);
    }

}
