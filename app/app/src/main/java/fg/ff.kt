package fg

import android.app.Activity
import android.content.Intent
import android.os.Bundle
import android.widget.Toast
import com.fkiab.zygisk.INAPP_DATA_SIGNATURE
import com.fkiab.zygisk.INAPP_PURCHASE_DATA
import com.fkiab.zygisk.Purchase_Successful
import com.fkiab.zygisk.RESPONSE_CODE
import com.fkiab.zygisk.data
import com.fkiab.zygisk.signature

// fake billing activity
class ff : Activity() {

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)

        val data = intent.getStringExtra(data())
        val signature = intent.getStringExtra(signature())

        val resultIntent = Intent()
        resultIntent.putExtra(RESPONSE_CODE(), 0)
        resultIntent.putExtra(INAPP_PURCHASE_DATA(), data)
        resultIntent.putExtra(INAPP_DATA_SIGNATURE(), signature)

        Toast.makeText(this, Purchase_Successful(), Toast.LENGTH_SHORT).show()

        setResult(RESULT_OK, resultIntent)
        finish()
    }
}