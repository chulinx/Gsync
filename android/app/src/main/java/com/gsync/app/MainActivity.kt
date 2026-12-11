package com.gsync.app

import android.Manifest
import android.app.Activity
import android.app.AlertDialog
import android.app.Dialog
import android.content.Intent
import android.content.pm.PackageManager
import android.graphics.Color
import android.graphics.Typeface
import android.graphics.drawable.ColorDrawable
import android.graphics.drawable.Drawable
import android.net.Uri
import android.os.Build
import android.os.Bundle
import android.os.Environment
import android.provider.Settings
import android.text.TextUtils
import android.util.Log
import android.view.Gravity
import android.view.View
import android.view.ViewGroup
import android.view.Window
import android.view.WindowManager
import android.webkit.JsPromptResult
import android.webkit.JsResult
import android.webkit.JavascriptInterface
import android.webkit.WebChromeClient
import android.webkit.WebResourceError
import android.webkit.WebResourceRequest
import android.webkit.WebView
import android.webkit.WebViewClient
import android.widget.AdapterView
import android.widget.BaseAdapter
import android.widget.EditText
import android.widget.FrameLayout
import android.widget.ImageView
import android.widget.LinearLayout
import android.widget.ListView
import android.widget.TextView
import android.widget.Toast
import org.json.JSONObject
import java.io.File
import uniffi.gsync_mobile.uiUrl

/**
 * 界面完全复用桌面端的配置页：内嵌 WebView 打开 127.0.0.1:47120。
 * 这样两端的添加游戏、冲突选择、自动发现设备体验完全一致。
 */
class MainActivity : Activity() {
    private lateinit var web: WebView
    private var retries = 0
    private var insetTop = 0
    private var insetBottom = 0

    companion object {
        private const val TAG = "Gsync"
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        GsyncService.ensureRunning(this)

        // 沉浸式状态栏：内容铺满全屏，由页面用 --sat/--sab 自己避让系统栏。
        // 页面固定浅色主题，状态栏/导航栏统一用深色图标。
        var flags = View.SYSTEM_UI_FLAG_LAYOUT_STABLE or
            View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN or
            View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION or
            View.SYSTEM_UI_FLAG_LIGHT_STATUS_BAR
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
            flags = flags or View.SYSTEM_UI_FLAG_LIGHT_NAVIGATION_BAR
        }
        window.decorView.systemUiVisibility = flags
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.Q) {
            window.isNavigationBarContrastEnforced = false
        }

        web = WebView(this).apply {
            layoutParams = ViewGroup.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.MATCH_PARENT,
            )
            settings.javaScriptEnabled = true
            settings.domStorageEnabled = true
            settings.allowFileAccess = false
            addJavascriptInterface(FolderBridge(), "GsyncAndroid")
            // 配置页用 alert/confirm 做删除确认；不设置 WebChromeClient 时
            // Android WebView 会直接忽略这些对话框（confirm 永远返回 false）。
            webChromeClient = object : WebChromeClient() {
                override fun onJsAlert(
                    view: WebView?,
                    url: String?,
                    message: String?,
                    result: JsResult?,
                ): Boolean {
                    if (result == null) return false
                    AlertDialog.Builder(this@MainActivity)
                        .setMessage(message)
                        .setPositiveButton("知道了") { _, _ -> result.confirm() }
                        .setOnCancelListener { result.cancel() }
                        .show()
                    return true
                }

                override fun onJsConfirm(
                    view: WebView?,
                    url: String?,
                    message: String?,
                    result: JsResult?,
                ): Boolean {
                    if (result == null) return false
                    AlertDialog.Builder(this@MainActivity)
                        .setMessage(message)
                        .setPositiveButton("确定") { _, _ -> result.confirm() }
                        .setNegativeButton("取消") { _, _ -> result.cancel() }
                        .setOnCancelListener { result.cancel() }
                        .show()
                    return true
                }

                override fun onJsPrompt(
                    view: WebView?,
                    url: String?,
                    message: String?,
                    defaultValue: String?,
                    result: JsPromptResult?,
                ): Boolean {
                    if (result == null) return false
                    val input = EditText(this@MainActivity).apply {
                        setText(defaultValue ?: "")
                        setSingleLine()
                    }
                    val box = FrameLayout(this@MainActivity).apply {
                        setPadding(dp(20), dp(12), dp(20), 0)
                        addView(
                            input,
                            FrameLayout.LayoutParams(
                                ViewGroup.LayoutParams.MATCH_PARENT,
                                ViewGroup.LayoutParams.WRAP_CONTENT,
                            ),
                        )
                    }
                    AlertDialog.Builder(this@MainActivity)
                        .setMessage(message)
                        .setView(box)
                        .setPositiveButton("确定") { _, _ -> result.confirm(input.text.toString()) }
                        .setNegativeButton("取消") { _, _ -> result.cancel() }
                        .setOnCancelListener { result.cancel() }
                        .show()
                    return true
                }
            }
            setOnApplyWindowInsetsListener { _, insets ->
                insetTop = insets.systemWindowInsetTop
                insetBottom = insets.systemWindowInsetBottom
                applyInsetsToPage()
                insets
            }
            webViewClient = object : WebViewClient() {
                override fun onPageFinished(view: WebView, url: String) {
                    applyInsetsToPage()
                }

                override fun onReceivedError(
                    view: WebView,
                    request: WebResourceRequest,
                    error: WebResourceError,
                ) {
                    // Rust 核心可能比 WebView 晚就绪几百毫秒，自动重试。
                    if (request.isForMainFrame && retries++ < 20) {
                        view.postDelayed({ view.loadUrl(uiUrl()) }, 500)
                    }
                }
            }
        }
        setContentView(web)
        showSplash()
        loadWhenReady()

        askNotificationPermission()
        askAllFilesAccess()
    }

    /** 先显示启动页，避免内核还没起来时 WebView 闪一下错误页。 */
    private fun showSplash() {
        val html = """
            <!doctype html><meta name="viewport" content="width=device-width,initial-scale=1">
            <style>
              html,body{height:100%;margin:0}
              body{display:flex;align-items:center;justify-content:center;background:#f7f7f8;
                color:#52525b;font:14px/1.6 -apple-system,"PingFang SC",sans-serif}
              .box{text-align:center}
              .sp{width:28px;height:28px;margin:0 auto 12px;border:3px solid #e6e6ea;
                border-top-color:#5b6cff;border-radius:50%;animation:r .8s linear infinite}
              @keyframes r{to{transform:rotate(360deg)}}
            </style>
            <div class="box"><div class="sp"></div>正在启动同步服务…</div>
        """.trimIndent()
        web.loadDataWithBaseURL(null, html, "text/html", "utf-8", null)
    }

    /** 轮询本地配置页，就绪后再真正加载。 */
    private fun loadWhenReady() {
        Thread {
            var ok = false
            for (i in 0 until 80) {
                ok = try {
                    val c = java.net.URL(uiUrl()).openConnection() as java.net.HttpURLConnection
                    c.connectTimeout = 300
                    c.readTimeout = 300
                    val code = c.responseCode
                    c.disconnect()
                    code in 200..399
                } catch (_: Exception) {
                    false
                }
                if (ok) break
                Thread.sleep(200)
            }
            runOnUiThread {
                retries = 0
                web.loadUrl(uiUrl())
            }
        }.start()
    }

    override fun onBackPressed() {
        if (web.canGoBack()) {
            web.goBack()
        } else {
            super.onBackPressed()
        }
    }

    /** 把系统栏高度换算成 CSS 像素交给页面，CSS 用它给内容留出安全间距。 */
    private fun applyInsetsToPage() {
        if (!::web.isInitialized) return
        val d = resources.displayMetrics.density
        val sat = insetTop / d
        val sab = insetBottom / d
        web.evaluateJavascript(
            "document.documentElement.style.setProperty('--sat','${sat}px');" +
                "document.documentElement.style.setProperty('--sab','${sab}px');",
            null,
        )
    }

    /** 供配置页 JS 调用：打开内置目录浏览器。 */
    private inner class FolderBridge {
        @JavascriptInterface
        fun pickFolder() {
            Log.i(TAG, "JS 请求选择目录")
            runOnUiThread { showFolderPicker() }
        }
    }

    private val cText = 0xFF171717.toInt()
    private val cMuted = 0xFF52525B.toInt()
    private val cBrand = 0xFF5B6CFF.toInt()

    private fun dp(v: Int): Int = (v * resources.displayMetrics.density).toInt()

    /** 列表行的触摸涟漪背景。 */
    private fun ripple(): Drawable? {
        val ta = obtainStyledAttributes(intArrayOf(android.R.attr.selectableItemBackground))
        val d = ta.getDrawable(0)
        ta.recycle()
        return d
    }

    /** 胶囊小按钮：上一级 / 新建文件夹。 */
    private fun chipButton(label: String): TextView = TextView(this).apply {
        text = label
        textSize = 13f
        setTextColor(cBrand)
        background = getDrawable(R.drawable.bg_chip)
        setPadding(dp(14), dp(8), dp(14), dp(8))
        isClickable = true
        isFocusable = true
    }

    /** 底部操作按钮。 */
    private fun actionButton(label: String, primary: Boolean): TextView = TextView(this).apply {
        text = label
        textSize = 15f
        gravity = Gravity.CENTER
        setTextColor(if (primary) Color.WHITE else cText)
        background = getDrawable(if (primary) R.drawable.bg_btn_primary else R.drawable.bg_btn_ghost)
        if (primary) setTypeface(typeface, Typeface.BOLD)
        isClickable = true
        isFocusable = true
    }

    /** 内置目录选择器：底部卡片式面板，支持进入子目录、上一级与新建文件夹。 */
    private fun showFolderPicker() {
        Log.i(TAG, "打开目录选择器")
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R && !Environment.isExternalStorageManager()) {
            Toast.makeText(this, "请先授予「访问所有文件」权限", Toast.LENGTH_LONG).show()
            askAllFilesAccess()
            return
        }

        val root = Environment.getExternalStorageDirectory()
        var current = root

        val dlg = Dialog(this)
        dlg.requestWindowFeature(Window.FEATURE_NO_TITLE)

        val sheet = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            background = getDrawable(R.drawable.bg_sheet)
            setPadding(dp(20), dp(18), dp(20), 0)
        }

        // 标题与关闭
        val head = LinearLayout(this).apply { orientation = LinearLayout.HORIZONTAL }
        val titles = LinearLayout(this).apply { orientation = LinearLayout.VERTICAL }
        titles.addView(TextView(this).apply {
            text = "选择存档目录"
            textSize = 17f
            setTextColor(cText)
            setTypeface(typeface, Typeface.BOLD)
        })
        titles.addView(TextView(this).apply {
            text = "选择游戏存档所在的文件夹"
            textSize = 12f
            setTextColor(cMuted)
            setPadding(0, dp(3), 0, 0)
        })
        head.addView(titles, LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f))
        head.addView(TextView(this).apply {
            text = "×"
            textSize = 22f
            setTextColor(cMuted)
            gravity = Gravity.CENTER
            setPadding(dp(12), 0, dp(2), dp(6))
            isClickable = true
            setOnClickListener { dlg.cancel() }
        })
        sheet.addView(head)

        // 当前路径
        val pathView = TextView(this).apply {
            text = root.absolutePath
            textSize = 12f
            setTextColor(cMuted)
            typeface = Typeface.MONOSPACE
            maxLines = 1
            ellipsize = TextUtils.TruncateAt.MIDDLE
            background = getDrawable(R.drawable.bg_input)
            setPadding(dp(12), dp(10), dp(12), dp(10))
        }
        sheet.addView(
            pathView,
            LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT,
            ).apply { topMargin = dp(14) },
        )

        // 操作胶囊
        val upBtn = chipButton("↑ 上一级")
        val newBtn = chipButton("＋ 新建文件夹")
        val chips = LinearLayout(this).apply {
            orientation = LinearLayout.HORIZONTAL
            addView(upBtn)
            addView(
                newBtn,
                LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.WRAP_CONTENT,
                    ViewGroup.LayoutParams.WRAP_CONTENT,
                ).apply { marginStart = dp(8) },
            )
        }
        sheet.addView(
            chips,
            LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT,
                ViewGroup.LayoutParams.WRAP_CONTENT,
            ).apply { topMargin = dp(12) },
        )

        // 目录列表
        val list = ListView(this).apply {
            divider = null
            dividerHeight = 0
            setSelector(ColorDrawable(Color.TRANSPARENT))
        }
        val empty = TextView(this).apply {
            text = "这里没有子文件夹"
            textSize = 13f
            setTextColor(cMuted)
            gravity = Gravity.CENTER
            visibility = View.GONE
        }
        val listBox = FrameLayout(this).apply {
            addView(
                list,
                FrameLayout.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT,
                    ViewGroup.LayoutParams.MATCH_PARENT,
                ),
            )
            addView(
                empty,
                FrameLayout.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT,
                    ViewGroup.LayoutParams.MATCH_PARENT,
                ),
            )
        }
        sheet.addView(
            listBox,
            LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f)
                .apply { topMargin = dp(6) },
        )

        val adapter = object : BaseAdapter() {
            var items: List<File> = emptyList()

            override fun getCount(): Int = items.size
            override fun getItem(position: Int): Any = items[position]
            override fun getItemId(position: Int): Long = position.toLong()

            override fun getView(position: Int, convertView: View?, parent: ViewGroup): View {
                val row = convertView as? LinearLayout ?: LinearLayout(this@MainActivity).apply {
                    orientation = LinearLayout.HORIZONTAL
                    gravity = Gravity.CENTER_VERTICAL
                    minimumHeight = dp(50)
                    setPadding(dp(10), 0, dp(10), 0)
                    background = ripple()
                    addView(
                        ImageView(this@MainActivity).apply { setImageResource(R.drawable.ic_folder) },
                        LinearLayout.LayoutParams(dp(22), dp(22)),
                    )
                    addView(
                        TextView(this@MainActivity).apply {
                            textSize = 15f
                            setTextColor(cText)
                            maxLines = 1
                            ellipsize = TextUtils.TruncateAt.END
                        },
                        LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f)
                            .apply { marginStart = dp(12) },
                    )
                }
                (row.getChildAt(1) as TextView).text = items[position].name
                return row
            }
        }
        list.adapter = adapter

        fun refresh() {
            pathView.text = current.absolutePath
            val dirs = current.listFiles { f -> f.isDirectory && !f.name.startsWith(".") }
                ?.sortedBy { it.name.lowercase() } ?: emptyList()
            adapter.items = dirs
            adapter.notifyDataSetChanged()
            list.setSelection(0)
            empty.visibility = if (dirs.isEmpty()) View.VISIBLE else View.GONE
            val atRoot = current.absolutePath == root.absolutePath
            upBtn.isEnabled = !atRoot
            upBtn.alpha = if (atRoot) 0.4f else 1f
        }

        list.onItemClickListener = AdapterView.OnItemClickListener { _, _, pos, _ ->
            adapter.items.getOrNull(pos)?.let {
                current = it
                refresh()
            }
        }
        upBtn.setOnClickListener {
            if (current.absolutePath != root.absolutePath) {
                current.parentFile?.let {
                    current = it
                    refresh()
                }
            }
        }
        newBtn.setOnClickListener {
            promptNewFolder(current) { created ->
                current = created
                refresh()
            }
        }

        val cancelBtn = actionButton("取消", false)
        val pickBtn = actionButton("选这个目录", true)
        val bar = LinearLayout(this).apply {
            orientation = LinearLayout.HORIZONTAL
            setPadding(0, dp(14), 0, dp(16))
            addView(cancelBtn, LinearLayout.LayoutParams(0, dp(46), 1f))
            addView(
                pickBtn,
                LinearLayout.LayoutParams(0, dp(46), 1f).apply { marginStart = dp(10) },
            )
        }
        sheet.addView(bar)

        cancelBtn.setOnClickListener { dlg.cancel() }
        pickBtn.setOnClickListener {
            deliverPicked(current.absolutePath)
            dlg.dismiss()
        }

        refresh()

        dlg.setContentView(sheet)
        dlg.window?.apply {
            setBackgroundDrawable(ColorDrawable(Color.TRANSPARENT))
            setLayout(
                ViewGroup.LayoutParams.MATCH_PARENT,
                (resources.displayMetrics.heightPixels * 0.72f).toInt(),
            )
            setGravity(Gravity.BOTTOM)
        }
        dlg.setOnCancelListener { deliverPicked(null) }
        dlg.show()
    }

    /** 新建文件夹的小弹窗，成功后回调新目录。 */
    private fun promptNewFolder(parent: File, onCreated: (File) -> Unit) {
        val input = EditText(this).apply {
            hint = "文件夹名称"
            setSingleLine()
            textSize = 15f
            setTextColor(cText)
            setHintTextColor(cMuted)
            background = getDrawable(R.drawable.bg_input)
            setPadding(dp(12), dp(10), dp(12), dp(10))
        }
        val box = FrameLayout(this).apply {
            setPadding(dp(20), dp(12), dp(20), 0)
            addView(
                input,
                FrameLayout.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT,
                    ViewGroup.LayoutParams.WRAP_CONTENT,
                ),
            )
        }
        val dialog = AlertDialog.Builder(this)
            .setTitle("新建文件夹")
            .setView(box)
            .setPositiveButton("创建") { _, _ ->
                val name = input.text.toString().trim()
                if (name.isEmpty() || name.contains('/')) {
                    Toast.makeText(this, "请输入不包含 / 的名称", Toast.LENGTH_SHORT).show()
                    return@setPositiveButton
                }
                val dir = File(parent, name)
                if (dir.exists()) {
                    Toast.makeText(this, "同名文件夹已存在", Toast.LENGTH_SHORT).show()
                } else if (!dir.mkdirs()) {
                    Toast.makeText(this, "创建失败，请检查文件权限", Toast.LENGTH_SHORT).show()
                } else {
                    onCreated(dir)
                }
            }
            .setNegativeButton("取消", null)
            .create()
        dialog.setOnShowListener {
            input.requestFocus()
            dialog.window?.setSoftInputMode(
                WindowManager.LayoutParams.SOFT_INPUT_STATE_ALWAYS_VISIBLE,
            )
        }
        dialog.show()
    }

    private fun deliverPicked(path: String?) {
        Log.i(TAG, "选择结果: $path")
        val arg = if (path == null) "null" else JSONObject.quote(path)
        web.evaluateJavascript("window.gsyncPickedFolder && window.gsyncPickedFolder($arg)", null)
    }

    private fun askNotificationPermission() {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU &&
            checkSelfPermission(Manifest.permission.POST_NOTIFICATIONS) != PackageManager.PERMISSION_GRANTED
        ) {
            requestPermissions(arrayOf(Manifest.permission.POST_NOTIFICATIONS), 10)
        }
    }

    /**
     * Android 11+ 需要「所有文件访问权限」才能读写 /sdcard/Android/data 下的游戏存档。
     */
    private fun askAllFilesAccess() {
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.R) return
        if (Environment.isExternalStorageManager()) return
        AlertDialog.Builder(this)
            .setTitle("需要文件访问权限")
            .setMessage(
                "Gsync 要同步 /sdcard 下的游戏存档，请在接下来的页面里把「访问所有文件」打开，然后返回。",
            )
            .setPositiveButton("去授权") { _, _ ->
                val intent = Intent(Settings.ACTION_MANAGE_ALL_FILES_ACCESS_PERMISSION)
                intent.data = Uri.parse("package:$packageName")
                try {
                    startActivity(intent)
                } catch (_: Exception) {
                    startActivity(Intent(Settings.ACTION_MANAGE_ALL_FILES_ACCESS_PERMISSION))
                }
            }
            .setNegativeButton("稍后", null)
            .show()
    }
}
