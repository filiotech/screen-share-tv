// SPDX-License-Identifier: GPL-3.0-or-later
package com.filiotech.screenshare

import android.app.Activity
import android.app.AlertDialog
import android.view.ViewParent
import android.widget.ScrollView
import android.widget.TextView

/** The components used and the full licence texts, which must travel with the app. */
object Licences {

    /** Title and file name in assets/licences. */
    private val FILES = listOf(
        "Publisher licence" to "licences/publisher-eula.txt",
        "Components" to "licences/components.txt",
        "GNU General Public License 3.0" to "licences/gpl-3.0.txt",
        "GNU Lesser General Public License 2.1" to "licences/lgpl-2.1.txt",
        "Apache License 2.0" to "licences/apache-2.0.txt",
        "SIL Open Font License 1.1 (DM Sans)" to "fonts/OFL.txt",
    )

    fun show(activity: Activity) {
        AlertDialog.Builder(activity)
            .setTitle(R.string.licences_button)
            .setItems(FILES.map { it.first }.toTypedArray()) { _, index ->
                val (title, file) = FILES[index]
                val dialog = AlertDialog.Builder(activity)
                    .setTitle(title)
                    .setMessage(activity.assets.open(file).bufferedReader().use { it.readText() })
                    .setPositiveButton(R.string.licences_close, null)
                    .show()
                makeScrollable(dialog)
            }
            .setNegativeButton(R.string.licences_close, null)
            .show()
    }

    /** Dialogs do not let their text take focus, so a remote could not scroll a long one. */
    private fun makeScrollable(dialog: AlertDialog) {
        var view: ViewParent? = dialog.findViewById<TextView>(android.R.id.message)?.parent
        while (view != null && view !is ScrollView) view = view.parent
        (view as? ScrollView)?.apply {
            isFocusable = true
            requestFocus()
        }
    }
}
