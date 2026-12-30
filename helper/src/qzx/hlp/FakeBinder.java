package qzx.hlp;

import android.app.Application;
import android.app.PendingIntent;
import android.content.ComponentName;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.os.Binder;
import android.os.Bundle;
import android.os.IBinder;
import android.os.IInterface;
import android.os.Parcel;
import android.os.RemoteException;

import org.json.JSONObject;

import java.util.ArrayList;
import java.util.Map;
import java.util.Objects;
import java.util.concurrent.atomic.AtomicInteger;

// Port of the anonymous `object : Binder(), IInterface` from
// MainModule.hookOnServiceConnected — the fake IInAppBillingService binder.
public final class FakeBinder extends Binder implements IInterface {

    // Monotonic request code generator so concurrent buy intents never collide
    // or overwrite each other's purchase payload in PendingIntent.
    private static final AtomicInteger sNextRequestCode = new AtomicInteger(1001);

    private final IBinder realBinder;
    private final Application app;
    private final boolean isGoogle;

    public FakeBinder(IBinder realBinder, Application app, boolean isGoogle) {
        this.realBinder = realBinder;
        this.app = app;
        this.isGoogle = isGoogle;
    }

    @Override
    public IBinder asBinder() {
        return this;
    }

    @Override
    public IInterface queryLocalInterface(String descriptor) {
        return this;
    }

    @SuppressWarnings("unchecked")
    @Override
    protected boolean onTransact(int code, Parcel data, Parcel reply, int flags)
            throws RemoteException {
        Hooker.log("code = " + code);
        if (reply == null || data == null) return true;

        int oldPos = data.dataPosition();
        try {
            data.enforceInterface(Strings.com_android_vending_billing_IInAppBillingService());
            int apiVersion = data.readInt();

            switch (code) {
                case 1: {
                    // isBillingSupported
                    reply.writeNoException();
                    if (isGoogle && apiVersion > 17) reply.writeInt(3);
                    else reply.writeInt(0);
                    return true;
                }

                case 2:
                case 901: {
                    // getSkuDetails
                    data.readString();                 // package name
                    String type = data.readString();   // type
                    data.readInt();                    // bundle length
                    Bundle skuBundle = Bundle.CREATOR.createFromParcel(data);

                    Bundle b = new Bundle();
                    b.putStringArrayList(Strings.DETAILS_LIST(),
                            Util.createDetailsList(skuBundle, type));
                    b.putInt(Strings.RESPONSE_CODE(), 0);
                    reply.writeNoException();
                    reply.writeInt(1);
                    b.writeToParcel(reply, 1);
                    return true;
                }

                case 3:
                case 8: {
                    // getBuyIntent
                    String packageName = data.readString();
                    String sku = data.readString();
                    String type = data.readString();
                    String developerPayload = data.readString();

                    String purchaseToken = Util.randomPurchaseToken();
                    String signature = Util.randomSignature();

                    JSONObject json = new JSONObject();
                    json.put(Strings.orderId(), Util.randomOrderId());
                    json.put(Strings.packageName(), packageName);
                    json.put(Strings.productId(), sku);
                    json.put(Strings.purchaseTime(), System.currentTimeMillis());
                    json.put(Strings.purchaseState(), 0);
                    json.put(Strings.developerPayload(), developerPayload);
                    json.put(Strings.purchaseToken(), purchaseToken);
                    String dataString = json.toString();

                    JSONObject prefsData = new JSONObject(dataString);
                    prefsData.put(Strings.signature(), signature);
                    prefsData.put(Strings.type(), type);
                    prefsData.remove(Strings.purchaseToken());

                    SharedPreferences prefs =
                            app.getSharedPreferences(Strings.fuck_iab(), Context.MODE_PRIVATE);
                    prefs.edit().putString(purchaseToken, prefsData.toString()).commit();

                    Intent intent = new Intent();
                    // The activity we spoof lives in the companion app, not in a
                    // bundled Xposed module, so its package/class are the app's own.
                    intent.setComponent(
                            new ComponentName(Strings.companion_pkg(), Strings.fake_billing()));
                    intent.putExtra(Strings.data(), dataString);
                    intent.putExtra(Strings.signature(), signature);

                    int requestCode = sNextRequestCode.getAndIncrement();
                    PendingIntent fakePendingIntent = PendingIntent.getActivity(
                            app, requestCode, intent,
                            PendingIntent.FLAG_ONE_SHOT | PendingIntent.FLAG_IMMUTABLE);

                    Bundle b = new Bundle();
                    b.putInt(Strings.RESPONSE_CODE(), 0);
                    b.putParcelable(Strings.BUY_INTENT(), fakePendingIntent);
                    reply.writeNoException();
                    reply.writeInt(1);
                    b.writeToParcel(reply, 1);
                    return true;
                }

                case 4:
                case 11: {
                    // getPurchases
                    data.readString();                 // package name
                    String type = data.readString();

                    ArrayList<String> items = new ArrayList<>();
                    ArrayList<String> datas = new ArrayList<>();
                    ArrayList<String> sigs = new ArrayList<>();

                    SharedPreferences prefs =
                            app.getSharedPreferences(Strings.fuck_iab(), Context.MODE_PRIVATE);
                    for (Map.Entry<String, ?> entry : prefs.getAll().entrySet()) {
                        Object raw = entry.getValue();
                        if (!(raw instanceof String)) continue;

                        JSONObject json;
                        try {
                            json = new JSONObject((String) raw);
                        } catch (Exception e) {
                            continue;
                        }
                        if (!Objects.equals(type, json.remove(Strings.type()))) continue;

                        json.put(Strings.purchaseToken(), entry.getKey());
                        json.put(Strings.autoRenewing(), true);
                        json.put(Strings.acknowledged(), true);
                        json.put(Strings.quantity(), 1);

                        Object sig = json.remove(Strings.signature());
                        String signature = sig instanceof String ? (String) sig : "";

                        items.add(json.getString(Strings.productId()));
                        datas.add(json.toString());
                        sigs.add(signature);
                    }

                    Bundle b = new Bundle();
                    b.putStringArrayList(Strings.INAPP_PURCHASE_ITEM_LIST(), items);
                    b.putInt(Strings.RESPONSE_CODE(), 0);
                    b.putStringArrayList(Strings.INAPP_PURCHASE_DATA_LIST(), datas);
                    b.putStringArrayList(Strings.INAPP_DATA_SIGNATURE_LIST(), sigs);
                    reply.writeNoException();
                    reply.writeInt(1);
                    b.writeToParcel(reply, 1);
                    return true;
                }

                case 5: {
                    // consume (bazaar)
                    data.readString();                 // package name
                    Util.removeFromPrefs(app, data.readString());
                    reply.writeNoException();
                    reply.writeInt(0);
                    return true;
                }

                case 7: {
                    // purchase config (bazaar)
                    Bundle b = new Bundle();
                    b.putBoolean(Strings.INTENT_V2_SUPPORT(), false);
                    b.putBoolean(Strings.INTENT_V3_SUPPORT(), false);
                    reply.writeNoException();
                    reply.writeInt(1);
                    b.writeToParcel(reply, 1);
                    return true;
                }

                case 9:
                case 902: {
                    // acknowledgePurchase
                    data.readString();                 // package name
                    String purchaseToken = data.readString();
                    data.readInt();                    // bundle length
                    Bundle.CREATOR.createFromParcel(data);

                    boolean purchaseExists = prefs().contains(purchaseToken);

                    Bundle b = new Bundle();
                    b.putInt(Strings.RESPONSE_CODE(), purchaseExists ? 0 : 1);
                    b.putString(Strings.DEBUG_MESSAGE(), "");
                    reply.writeNoException();
                    reply.writeInt(1);
                    b.writeToParcel(reply, 1);
                    return true;
                }

                case 12: {
                    // consume purchase
                    data.readString();                 // package name
                    Util.removeFromPrefs(app, data.readString());

                    Bundle b = new Bundle();
                    b.putInt(Strings.RESPONSE_CODE(), 0);
                    b.putString(Strings.DEBUG_MESSAGE(), "");
                    reply.writeNoException();
                    reply.writeInt(1);
                    b.writeToParcel(reply, 1);
                    return true;
                }

                default: {
                    // Pass anything we do not know about through to the real
                    // binder — from the parcel head so the remote re-reads the
                    // interface token itself.
                    data.setDataPosition(oldPos);
                    return realBinder.transact(code, data, reply, flags);
                }
            }
        } catch (RemoteException e) {
            throw e;
        } catch (Exception e) {
            Hooker.log("FakeBinder.onTransact code=" + code + " err=" + e);
            return false;
        } finally {
            data.setDataPosition(oldPos);
        }
    }

    private SharedPreferences prefs() {
        return app.getSharedPreferences(Strings.fuck_iab(), Context.MODE_PRIVATE);
    }
}
