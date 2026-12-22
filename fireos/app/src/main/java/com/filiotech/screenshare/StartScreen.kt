// SPDX-License-Identifier: GPL-3.0-or-later
package com.filiotech.screenshare

import android.app.Activity
import android.graphics.BitmapFactory
import android.graphics.Color
import android.graphics.Typeface
import android.graphics.drawable.BitmapDrawable
import android.graphics.drawable.GradientDrawable
import android.text.SpannableString
import android.text.Spanned
import android.text.style.ForegroundColorSpan
import android.text.style.TypefaceSpan
import android.view.View
import android.view.ViewGroup
import android.view.inputmethod.EditorInfo
import android.view.inputmethod.InputMethodManager
import android.widget.Button
import android.widget.EditText
import android.widget.ImageView
import android.widget.LinearLayout
import android.widget.TextView

/** What the TV shows while no phone is mirroring: the steps, naming, help and about pages. */
class StartScreen(
    private val activity: Activity,
    private val settings: ReceiverSettings,
    private val onRenamed: () -> Unit,
) {
    private enum class Page(val title: Int) {
        READY(R.string.ready_title),
        NAME(R.string.name_title),
        HELP(R.string.help_title),
        ABOUT(R.string.about_title),
    }

    private class Item(val title: CharSequence, val detail: CharSequence)

    private val regular = Typeface.createFromAsset(activity.assets, "fonts/DMSans_400Regular.ttf")
    private val bold = Typeface.createFromAsset(activity.assets, "fonts/DMSans_700Bold.ttf")
    private val scene = SCENES[settings.nextLaunch() % SCENES.size]

    val view: View = activity.findViewById(R.id.start_screen)
    private val statusView: TextView = text(R.id.status, regular)
    private val statusDot: View = view.findViewById(R.id.status_dot)
    private val titleView: TextView = text(R.id.page_title, bold)
    private val items: LinearLayout = view.findViewById(R.id.items)
    private val aboutShade: View = view.findViewById(R.id.about_shade)
    private val nameForm: View = view.findViewById(R.id.name_form)
    private val nameInput = text(R.id.name_input, regular) as EditText

    private val helpButton = button(R.id.help_button, "help.png") { show(Page.HELP) }
    private val nameButton = button(R.id.name_button) { show(Page.NAME) }
    private val aboutButton = button(R.id.about_button) { show(Page.ABOUT) }
    private val saveButton = button(R.id.save_button) { if (nameInput.text.isNotBlank()) rename(nameInput.text.toString()) }
    private val automaticButton = button(R.id.automatic_button) { rename("") }
    private val backButton = button(R.id.back_button, "back.png") { show(Page.READY) }
    private val licencesButton = button(R.id.licences_button) { Licences.show(activity) }

    private var page = Page.READY
    private var receiverName = settings.receiverName
    private var error: String? = null

    init {
        text(R.id.brand, bold)
        text(R.id.name_label, bold)
        text(R.id.name_help, regular)
        view.findViewById<ImageView>(R.id.scene).setImageBitmap(image("scenes/${scene.name}.webp"))
        view.findViewById<ImageView>(R.id.mark).setImageBitmap(image("marks/${scene.name}.png"))
        nameInput.setOnEditorActionListener { _, action, _ ->
            if (action == EditorInfo.IME_ACTION_DONE && nameInput.text.isNotBlank()) rename(nameInput.text.toString())
            action == EditorInfo.IME_ACTION_DONE
        }
        show(Page.READY)
    }

    fun update(name: String, status: String, ready: Boolean, error: String?) {
        statusView.text = status
        statusDot.isActivated = ready
        if (name != receiverName || error != this.error) {
            receiverName = name
            this.error = error
            if (page == Page.READY) fillItems()
        }
    }

    /** Puts the remote's focus back when the start screen returns after mirroring. */
    fun focus() {
        firstControl().requestFocus()
    }

    /** True when Back was used to leave a page; false on the first page. */
    fun back(): Boolean {
        if (page == Page.READY) return false
        show(Page.READY)
        return true
    }

    private fun rename(name: String) {
        settings.receiverName = name
        receiverName = settings.receiverName
        onRenamed()
        show(Page.READY)
    }

    private fun show(newPage: Page) {
        hideKeyboard()
        page = newPage
        titleView.setText(page.title)
        (titleView.layoutParams as ViewGroup.MarginLayoutParams).bottomMargin =
            dp(if (page == Page.READY) 28 else 16)

        val visible = when (page) {
            Page.READY -> listOf(helpButton, nameButton, aboutButton)
            Page.NAME -> listOf(saveButton, automaticButton, backButton)
            Page.HELP -> listOf(backButton)
            Page.ABOUT -> listOf(backButton, licencesButton)
        }
        aboutShade.visibility = if (page == Page.ABOUT) View.VISIBLE else View.GONE
        nameForm.visibility = if (page == Page.NAME) View.VISIBLE else View.GONE
        if (page == Page.NAME) {
            nameInput.setText(receiverName)
            nameInput.setSelection(nameInput.length())
        }
        fillItems()
        visible.forEach { it.visibility = View.VISIBLE }
        firstControl().requestFocus()
        listOf(
            helpButton, nameButton, aboutButton,
            saveButton, automaticButton, backButton, licencesButton,
        ).filter { it !in visible }.forEach { it.visibility = View.GONE }
    }

    private fun firstControl(): View = when (page) {
        Page.READY -> helpButton
        Page.NAME -> nameInput
        Page.HELP, Page.ABOUT -> backButton
    }

    private fun fillItems() {
        items.removeAllViews()
        val message = error
        val list = when {
            page == Page.READY && message != null -> listOf(Item(activity.getString(R.string.error_title), message))
            page == Page.READY -> listOf(
                item(R.string.step_network, R.string.step_network_detail),
                item(R.string.step_control_centre, R.string.step_control_centre_detail),
                Item(activity.getText(R.string.step_choose), withName(R.string.step_choose_detail)),
            )
            page == Page.HELP -> listOf(
                item(R.string.help_control_centre, R.string.help_control_centre_detail),
                item(R.string.help_missing, R.string.help_missing_detail),
                item(R.string.help_stop, R.string.help_stop_detail),
            )
            page == Page.ABOUT -> listOf(
                item(R.string.about_free, R.string.about_free_detail),
                Item(
                    activity.getText(R.string.about_open_source),
                    activity.getString(R.string.about_open_source_detail, Diagnostics.appVersion(activity)),
                ),
                item(R.string.about_disclaimer, R.string.about_disclaimer_detail),
            )
            else -> emptyList()
        }
        val numbered = page == Page.HELP || (page == Page.READY && message == null)
        list.forEachIndexed { index, item -> addItem(item, if (numbered) index + 1 else null) }
    }

    private fun addItem(item: Item, number: Int?) {
        val row = activity.layoutInflater.inflate(R.layout.start_item, items, false)
        row.findViewById<TextView>(R.id.item_title).apply {
            typeface = bold
            text = item.title
        }
        row.findViewById<TextView>(R.id.item_detail).apply {
            typeface = regular
            text = item.detail
            // The licence sentences need the full width of the column.
            if (page == Page.ABOUT) (parent as View).layoutParams.width = ViewGroup.LayoutParams.MATCH_PARENT
        }
        row.findViewById<TextView>(R.id.item_number).apply {
            visibility = if (number == null) View.GONE else View.VISIBLE
            typeface = bold
            text = number?.toString()
            setTextColor(scene.accent)
            background = GradientDrawable().apply {
                shape = GradientDrawable.OVAL
                setColor(withAlpha(scene.accent, 0x21))
                setStroke(dp(1), withAlpha(scene.accent, 0x78))
            }
        }
        (row.layoutParams as ViewGroup.MarginLayoutParams).bottomMargin = dp(if (page == Page.READY) 20 else 12)
        items.addView(row)
    }

    private fun item(title: Int, detail: Int) = Item(activity.getText(title), activity.getText(detail))

    /** The receiver name in the background's highlight colour. */
    private fun withName(res: Int): CharSequence {
        val sentence = activity.getString(res, receiverName)
        val start = sentence.indexOf(receiverName)
        return SpannableString(sentence).apply {
            setSpan(ForegroundColorSpan(scene.accent), start, start + receiverName.length, Spanned.SPAN_EXCLUSIVE_EXCLUSIVE)
            setSpan(BoldSpan(bold), start, start + receiverName.length, Spanned.SPAN_EXCLUSIVE_EXCLUSIVE)
        }
    }

    private class BoldSpan(private val face: Typeface) : TypefaceSpan("") {
        override fun updateDrawState(paint: android.text.TextPaint) {
            paint.typeface = face
        }

        override fun updateMeasureState(paint: android.text.TextPaint) {
            paint.typeface = face
        }
    }

    private fun text(id: Int, face: Typeface): TextView = view.findViewById<TextView>(id).apply { typeface = face }

    private fun button(id: Int, icon: String? = null, onClick: () -> Unit): Button =
        view.findViewById<Button>(id).apply {
            typeface = bold
            setOnClickListener { onClick() }
            if (icon != null) {
                val drawable = BitmapDrawable(resources, image(icon)).apply {
                    setTintList(textColors)
                    setBounds(0, 0, dp(18), dp(18))
                }
                setCompoundDrawablesRelative(drawable, null, null, null)
                compoundDrawablePadding = dp(7)
            }
        }

    private fun hideKeyboard() {
        activity.getSystemService(InputMethodManager::class.java).hideSoftInputFromWindow(view.windowToken, 0)
    }

    private fun image(path: String) = activity.assets.open(path).use { BitmapFactory.decodeStream(it) }

    private fun dp(value: Int) = (value * activity.resources.displayMetrics.density + 0.5f).toInt()

    private fun withAlpha(color: Int, alpha: Int) =
        Color.argb(alpha, Color.red(color), Color.green(color), Color.blue(color))

    private class Scene(val name: String, accent: String) {
        val accent = Color.parseColor(accent)
    }

    private companion object {
        /** The order and highlight colours are the same as on Vega OS. */
        val SCENES = listOf(
            Scene("lake-sunset", "#FFB478"),
            Scene("alpine-sunrise", "#FFAB99"),
            Scene("earth", "#67D6FF"),
            Scene("northern-lights", "#55EDBF"),
            Scene("desert-dunes", "#FFA458"),
            Scene("galaxy", "#D0AAFF"),
            Scene("moonlit-coast", "#FFDA92"),
        )
    }
}
