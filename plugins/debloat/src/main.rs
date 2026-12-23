// debloat                      show what would change (nothing is modified)
// debloat --apply              apply (admin); the old value of every change is written to the undo file BEFORE the change
// debloat --undo               put every value and service back exactly as it was
// debloat <cmd> <group>        the same for one optional group, each with its own undo file (rtaskmgr's Speed page uses them):
//   updaters   third-party updater services and tasks off, one weekly `winget upgrade --all` task instead (browsers keep theirs)
//   defender   Defender exclusions for build caches and game libraries (opt-in: those folders are no longer scanned)
//   ntfs       NTFS stops updating last-access times and creating 8.3 short names (after a reboot)
//   dns        ad and tracker domains blocked in the hosts file
//   background Store apps kept out of the background, no peer-to-peer update sharing, startup apps without Explorer's delay
//   vbs        virtualization-based security and memory integrity off (opt-in: faster games, weaker protection; after a reboot)
//   services   the user's own service kill list: legacy helpers, Delivery Optimization, printing, search indexing, shadow copies,
//              the Edge background updater (its folder is deleted and not restored), hibernation, search and more — after a reboot
//   hibernate  hibernation and fast startup on, the power button hibernates, a Ctrl+Alt+H 'Hibernate' shortcut on the desktop
//   watermark  the 'Activate Windows' text gone: paint/notification policies, licensing services and their restart tasks off
//              (Store and Office licensing may complain — the toggle's description says so; reversible)
// debloat --status <group>     prints on/off; exit code 0 = applied (its undo file exists)
//
// Only reversible things. The base list does not touch on purpose: Windows Update, Print Spooler, Xbox/Game services, SysMain,
// installed apps, browser updaters (a browser must patch itself quickly), Microsoft domains in hosts (Defender flags that as
// hijacking). The 'services' group is the user's own, more aggressive kill list — printing, search indexing and shadow copies go
// there by their explicit choice, and its description names what stops working.
// Side effect worth knowing: Edge shows "managed by your organization" while its two policies below are set.
use std::{
    env,
    fs::{self, File, OpenOptions},
    io::{self, Write},
    path::{Path, PathBuf},
    process::Command,
};
use winrust_common::{reg, t, tf, tweaks::{bg_regs, ntfs_regs, vbs_regs}};

// (service, what it is for). A function, not a `const`: `t!` needs the language at run time.
fn services() -> Vec<(&'static str, &'static str)> {
    vec![
        ("DiagTrack", t!("Подключённые пользовательские возможности и телеметрия", "Connected User Experiences and Telemetry", ja: "接続済みユーザー エクスペリエンスとテレメトリ", pt: "Experiências de Usuário Conectadas e Telemetria", zh: "已连接用户体验和遥测", es: "Experiencias del usuario y telemetría asociadas", de: "Verbundene Benutzererfahrungen und Telemetrie", fr: "Expériences des utilisateurs connectés et télémétrie", tr: "Bağlı Kullanıcı Deneyimleri ve Telemetri", tw: "連線的使用者體驗和遙測", uk: "Підключені можливості користувача та телеметрія")),
        ("dmwappushservice", t!("Маршрутизация push-сообщений WAP (помощник телеметрии)", "WAP push message routing (telemetry helper)", ja: "WAP プッシュ メッセージのルーティング (テレメトリの補助)", pt: "Roteamento de mensagens push WAP (auxiliar de telemetria)", zh: "WAP 推送消息路由（遥测辅助服务）", es: "Enrutamiento de mensajes push WAP (ayudante de telemetría)", de: "WAP-Push-Nachrichtenrouting (Telemetrie-Helfer)", fr: "Routage des messages Push WAP (auxiliaire de télémétrie)", tr: "WAP push ileti yönlendirme (telemetri yardımcısı)", tw: "WAP 推播訊息路由（遙測輔助服務）", uk: "Маршрутизація push-повідомлень WAP (помічник телеметрії)")),
        ("MapsBroker", t!("загруженные карты", "downloaded maps", ja: "ダウンロードした地図", pt: "mapas baixados", zh: "已下载的地图", es: "mapas descargados", de: "heruntergeladene Karten", fr: "Cartes téléchargées", tr: "indirilen haritalar", tw: "已下載的地圖", uk: "завантажені мапи")),
        ("RetailDemo", t!("режим демонстрации в магазине", "retail demo mode", ja: "小売店デモ モード", pt: "modo de demonstração de varejo", zh: "零售演示模式", es: "modo de demostración comercial", de: "Einzelhandels-Demomodus", fr: "Mode Démo du commerce", tr: "perakende demo modu", tw: "零售示範模式", uk: "режим демонстрації в магазині")),
        ("WerSvc", t!("Отчёты об ошибках Windows", "Windows Error Reporting", ja: "Windows エラー報告", pt: "Relatório de Erros do Windows", zh: "Windows 错误报告", es: "Informe de errores de Windows", de: "Windows-Fehlerberichterstattung", fr: "Rapport d’erreurs Windows", tr: "Windows Hata Raporlama", tw: "Windows 錯誤報告", uk: "Звіти про помилки Windows")),
        ("Fax", t!("Факс", "Fax", ja: "FAX", pt: "Fax", zh: "传真", fr: "Télécopie", tr: "Faks", tw: "傳真", uk: "Факс")),
        ("DPS", t!("Служба политики диагностики (средства устранения неполадок)", "Diagnostic Policy Service (troubleshooters)", ja: "診断ポリシー サービス (トラブルシューティング)", pt: "Serviço de Política de Diagnóstico (solucionadores de problemas)", zh: "诊断策略服务（疑难解答）", es: "Servicio de directivas de diagnóstico (solucionadores de problemas)", de: "Diagnoserichtliniendienst (Problembehandlungen)", fr: "Service de stratégie de diagnostic (utilitaires de résolution des problèmes)", tr: "Tanılama İlkesi Hizmeti (sorun gidericiler)", tw: "診斷原則服務（疑難排解員）", uk: "Служба політики діагностики (засоби виправлення неполадок)")),
        ("WdiServiceHost", t!("узел службы диагностики (нужна DPS)", "diagnostic service host (needs DPS)", ja: "診断サービス ホスト (DPS が必要)", pt: "host do serviço de diagnóstico (precisa do DPS)", zh: "诊断服务主机（需要 DPS）", es: "host del servicio de diagnóstico (necesita DPS)", de: "Diagnosedienst-Host (benötigt DPS)", fr: "Hôte du service de diagnostic (nécessite DPS)", tr: "tanılama hizmeti ana bilgisayarı (DPS gerekir)", tw: "診斷服務主機（需要 DPS）", uk: "вузол служби діагностики (потрібна DPS)")),
        ("WdiSystemHost", t!("системный узел диагностики (нужна DPS)", "diagnostic system host (needs DPS)", ja: "診断システム ホスト (DPS が必要)", pt: "host do sistema de diagnóstico (precisa do DPS)", zh: "诊断系统主机（需要 DPS）", es: "host del sistema de diagnóstico (necesita DPS)", de: "Diagnosesystem-Host (benötigt DPS)", fr: "Hôte du système de diagnostic (nécessite DPS)", tr: "tanılama sistemi ana bilgisayarı (DPS gerekir)", tw: "診斷系統主機（需要 DPS）", uk: "системний вузол діагностики (потрібна DPS)")),
        ("whesvc", t!("Работоспособность и оптимизированные возможности Windows", "Windows Health and Optimized Experiences", ja: "Windows の正常性と最適化されたエクスペリエンス", pt: "Saúde e Experiências Otimizadas do Windows", zh: "Windows 运行状况和优化体验", es: "Experiencias optimizadas y de salud de Windows", de: "Windows-Integrität und optimierte Erfahrungen", fr: "Expériences Windows relatives à l’intégrité et à l’optimisation", tr: "Windows Sağlık ve İyileştirilmiş Deneyimler", tw: "Windows 健全狀況與最佳化體驗", uk: "Працездатність та оптимізовані можливості Windows")),
        ("TrkWks", t!("распределённое отслеживание ссылок", "distributed link tracking", ja: "分散リンク トラッキング", pt: "rastreamento de links distribuído", zh: "分布式链接跟踪", es: "seguimiento de vínculos distribuidos", de: "Nachverfolgung verteilter Verknüpfungen", fr: "Suivi des liens distribués", tr: "dağıtılmış bağlantı izleme", tw: "分散式連結追蹤", uk: "розподілене відстеження посилань")),
        ("WSAIFabricSvc", t!("Windows AI Fabric (возможности Copilot+/Recall)", "Windows AI Fabric (Copilot+/Recall features)", ja: "Windows AI Fabric (Copilot+/Recall の機能)", pt: "Windows AI Fabric (recursos do Copilot+/Recall)", zh: "Windows AI Fabric（Copilot+/Recall 功能）", es: "Windows AI Fabric (funciones de Copilot+/Recall)", de: "Windows AI Fabric (Funktionen von Copilot+/Recall)", fr: "Infrastructure IA Windows (fonctionnalités Copilot+/Recall)", tr: "Windows AI Fabric (Copilot+/Recall özellikleri)", tw: "Windows AI Fabric（Copilot+/Recall 功能）", uk: "Windows AI Fabric (можливості Copilot+/Recall)")),
        // InventorySvc: rust-explorer's install already disables them with its own backup; PcaSvc stays on (older games)
    ]
}

// (key, value, DWORD data, what it does). A function, not a `const`: `t!` needs the language at run time.
fn regs() -> Vec<(&'static str, &'static str, u32, &'static str)> {
    vec![
        (r"HKLM\SOFTWARE\Policies\Microsoft\Windows\DataCollection", "AllowTelemetry", 0, t!("телеметрия на минимуме", "telemetry to the minimum", ja: "テレメトリを最小限に", pt: "telemetria no mínimo", zh: "遥测降到最低", es: "telemetría al mínimo", de: "Telemetrie auf das Minimum", fr: "Télémétrie réduite au minimum", tr: "telemetri en aza insin", tw: "遙測降至最低", uk: "телеметрія на мінімумі")),
        (r"HKLM\SOFTWARE\Policies\Microsoft\Windows\DataCollection", "DoNotShowFeedbackNotifications", 1, t!("без всплывающих запросов отзывов", "no feedback pop-ups", ja: "フィードバックのポップアップなし", pt: "sem pop-ups de comentários", zh: "不弹出反馈请求", es: "sin ventanas de comentarios", de: "keine Feedback-Popups", fr: "Aucune fenêtre contextuelle de commentaires", tr: "geri bildirim pencereleri açılmasın", tw: "不顯示意見反應彈出視窗", uk: "без спливних запитів відгуків")),
        (r"HKLM\SOFTWARE\Policies\Microsoft\Windows\WindowsCopilot", "TurnOffWindowsCopilot", 1, t!("Copilot выключен", "Copilot off", ja: "Copilot を無効化", pt: "Copilot desligado", zh: "关闭 Copilot", es: "Copilot apagado", de: "Copilot aus", fr: "Copilot désactivé", tr: "Copilot kapalı", tw: "關閉 Copilot", uk: "Copilot вимкнено")),
        (r"HKLM\SOFTWARE\Policies\Microsoft\Windows\WindowsAI", "DisableAIDataAnalysis", 1, t!("Recall: без снимков экрана", "Recall: no snapshots of your screen", ja: "Recall: 画面のスナップショットを保存しない", pt: "Recall: sem capturas da tela", zh: "Recall：不截取屏幕快照", es: "Recall: sin capturas de tu pantalla", de: "Recall: keine Schnappschüsse Ihres Bildschirms", fr: "Recall : aucune capture de votre écran", tr: "Recall ekran görüntüsü almasın", tw: "Recall：不擷取螢幕快照", uk: "Recall: без знімків екрана")),
        (r"HKLM\SOFTWARE\Policies\Microsoft\Windows\CloudContent", "DisableWindowsConsumerFeatures", 1, t!("без предложенных и навязанных приложений", "no suggested/promoted apps", ja: "おすすめアプリやプロモーション アプリなし", pt: "sem apps sugeridos/promovidos", zh: "不推荐或预装推广应用", es: "sin aplicaciones sugeridas/promocionadas", de: "keine vorgeschlagenen/beworbenen Apps", fr: "Aucune application suggérée ou mise en avant", tr: "önerilen/tanıtılan uygulama yok", tw: "不顯示建議或推廣應用程式", uk: "без рекомендованих і нав'язаних програм")),
        (r"HKLM\SOFTWARE\Policies\Microsoft\Windows\CloudContent", "DisableCloudOptimizedContent", 1, t!("без контента из облака", "no cloud-driven content", ja: "クラウド配信のコンテンツなし", pt: "sem conteúdo da nuvem", zh: "不加载云端内容", es: "sin contenido desde la nube", de: "keine cloudbasierten Inhalte", fr: "Aucun contenu provenant du cloud", tr: "buluttan gelen içerik yok", tw: "不載入雲端內容", uk: "без хмарного вмісту")),
        (r"HKLM\SOFTWARE\Policies\Microsoft\Windows\CloudContent", "DisableSoftLanding", 1, t!("без советов и подсказок Windows", "no Windows tips and tricks", ja: "Windows のヒントなし", pt: "sem dicas do Windows", zh: "不显示 Windows 提示和技巧", es: "sin consejos y trucos de Windows", de: "keine Windows-Tipps und -Tricks", fr: "Aucun conseil ni astuce Windows", tr: "Windows ipucu ve numaraları yok", tw: "不顯示 Windows 提示與技巧", uk: "без порад і підказок Windows")),
        (r"HKLM\SOFTWARE\Policies\Microsoft\Windows\AdvertisingInfo", "DisabledByGroupPolicy", 1, t!("без рекламного идентификатора", "no advertising ID", ja: "広告 ID なし", pt: "sem ID de publicidade", zh: "不使用广告 ID", es: "sin id. de publicidad", de: "keine Werbe-ID", fr: "Aucun identifiant publicitaire", tr: "reklam kimliği yok", tw: "停用廣告識別碼", uk: "без рекламного ідентифікатора")),
        (r"HKLM\SOFTWARE\Policies\Microsoft\Windows\System", "EnableActivityFeed", 0, t!("без истории действий (временная шкала)", "no activity history (Timeline)", ja: "アクティビティ履歴 (タイムライン) なし", pt: "sem histórico de atividades (Linha do Tempo)", zh: "无活动历史记录（时间线）", es: "sin historial de actividad (Escala de tiempo)", de: "kein Aktivitätsverlauf (Zeitleiste)", fr: "Aucun historique des activités (Chronologie)", tr: "etkinlik geçmişi (Zaman Çizelgesi) yok", tw: "停用活動歷程記錄（時間軸）", uk: "без історії дій (часова шкала)")),
        (r"HKLM\SOFTWARE\Policies\Microsoft\Windows\System", "PublishUserActivities", 0, t!("история действий остаётся локальной", "activity history stays local", ja: "アクティビティ履歴をローカルにのみ保持", pt: "histórico de atividades fica local", zh: "活动历史仅保存在本地", es: "el historial de actividad se queda en el equipo", de: "Der Aktivitätsverlauf bleibt lokal", fr: "L’historique des activités reste sur cet appareil", tr: "etkinlik geçmişi yerel kalır", tw: "活動歷程記錄僅保留於本機", uk: "історія дій залишається локальною")),
        (r"HKLM\SOFTWARE\Policies\Microsoft\Windows\GameDVR", "AllowGameDVR", 0, t!("фоновая запись Game Bar выключена", "Game Bar background capture off", ja: "Game Bar のバックグラウンド録画を無効化", pt: "captura em segundo plano do Game Bar desligada", zh: "关闭 Game Bar 后台录制", es: "captura en segundo plano de Game Bar apagada", de: "Hintergrundaufnahme der Game Bar aus", fr: "Capture en arrière-plan de la Game Bar désactivée", tr: "Game Bar arka plan kaydı kapalı", tw: "關閉 Game Bar 背景錄製", uk: "фоновий запис Game Bar вимкнено")),
        (r"HKLM\SOFTWARE\Policies\Microsoft\Edge", "StartupBoostEnabled", 0, t!("Edge не подгружается при входе", "Edge does not preload at sign-in", ja: "サインイン時に Edge を先読みしない", pt: "o Edge não é pré-carregado ao entrar", zh: "登录时不预加载 Edge", es: "Edge no se precarga al iniciar sesión", de: "Edge lädt sich bei der Anmeldung nicht vor", fr: "Edge ne se précharge pas à la connexion", tr: "Edge oturum açınca önceden yüklenmez", tw: "登入時不預先載入 Edge", uk: "Edge не завантажується заздалегідь під час входу")),
        (r"HKLM\SOFTWARE\Policies\Microsoft\Edge", "BackgroundModeEnabled", 0, t!("Edge не работает после закрытия", "Edge does not run after it is closed", ja: "閉じた後に Edge を実行しない", pt: "o Edge não continua após fechar", zh: "关闭 Edge 后不后台运行", es: "Edge no sigue en marcha tras cerrarlo", de: "Edge läuft nach dem Schließen nicht weiter", fr: "Edge ne s’exécute pas après sa fermeture", tr: "Edge kapatılınca çalışmaya devam etmez", tw: "關閉 Edge 後不在背景執行", uk: "Edge не працює у фоні після закриття")),
        (r"HKCU\Software\Policies\Microsoft\Windows\Explorer", "DisableSearchBoxSuggestions", 1, t!("без веб-результатов в поиске", "no web results in search", ja: "検索に Web の結果を出さない", pt: "sem resultados da web na pesquisa", zh: "搜索中不显示网络结果", es: "sin resultados web en la búsqueda", de: "keine Webergebnisse in der Suche", fr: "Aucun résultat Web dans la recherche", tr: "aramada web sonuçları yok", tw: "搜尋中不顯示網頁結果", uk: "без вебрезультатів у пошуку")),
        (r"HKCU\Software\Microsoft\Windows\CurrentVersion\ContentDeliveryManager", "SilentInstalledAppsEnabled", 0, t!("без приложений, установленных без спроса", "no apps installed behind your back", ja: "無断でインストールされるアプリなし", pt: "sem apps instalados pelas suas costas", zh: "不在后台偷偷安装应用", es: "sin aplicaciones instaladas a tus espaldas", de: "keine heimlich installierten Apps", fr: "Aucune application installée à votre insu", tr: "arkandan uygulama yüklenmez", tw: "不在背景偷偷安裝應用程式", uk: "без програм, установлених без дозволу")),
        (r"HKCU\Software\Microsoft\Windows\CurrentVersion\ContentDeliveryManager", "PreInstalledAppsEnabled", 0, t!("без предустановленных навязанных приложений", "no pre-installed promoted apps", ja: "プリインストールされたプロモーション アプリなし", pt: "sem apps promovidos pré-instalados", zh: "不预装推广应用", es: "sin aplicaciones promocionadas preinstaladas", de: "keine vorinstallierten beworbenen Apps", fr: "Aucune application mise en avant préinstallée", tr: "önceden yüklenmiş tanıtım uygulamaları yok", tw: "不預先安裝推廣應用程式", uk: "без попередньо встановлених нав'язаних програм")),
        (r"HKCU\Software\Microsoft\Windows\CurrentVersion\ContentDeliveryManager", "OemPreInstalledAppsEnabled", 0, t!("без навязанных приложений от OEM", "no OEM promoted apps", ja: "OEM のプロモーション アプリなし", pt: "sem apps promovidos do OEM", zh: "不预装 OEM 推广应用", es: "sin aplicaciones promocionadas del fabricante", de: "keine vom OEM beworbenen Apps", fr: "Aucune application mise en avant par le fabricant", tr: "üretici tanıtım uygulamaları yok", tw: "不預先安裝 OEM 推廣應用程式", uk: "без нав'язаних програм від OEM")),
        (r"HKCU\Software\Microsoft\Windows\CurrentVersion\ContentDeliveryManager", "SystemPaneSuggestionsEnabled", 0, t!("без рекламы в меню «Пуск»", "no ads in Start", ja: "スタート メニューの広告なし", pt: "sem anúncios no menu Iniciar", zh: "开始菜单无广告", es: "sin anuncios en Inicio", de: "keine Werbung im Startmenü", fr: "Aucune publicité dans Démarrer", tr: "Başlat'ta reklam yok", tw: "開始功能表無廣告", uk: "без реклами в меню «Пуск»")),
        (r"HKCU\Software\Microsoft\Windows\CurrentVersion\ContentDeliveryManager", "SubscribedContent-338388Value", 0, t!("без предложений в меню «Пуск»", "no suggestions in Start", ja: "スタート メニューのおすすめなし", pt: "sem sugestões no menu Iniciar", zh: "开始菜单无建议", es: "sin sugerencias en Inicio", de: "keine Vorschläge im Startmenü", fr: "Aucune suggestion dans Démarrer", tr: "Başlat'ta öneri yok", tw: "開始功能表無建議", uk: "без пропозицій у меню «Пуск»")),
        (r"HKCU\Software\Microsoft\Windows\CurrentVersion\ContentDeliveryManager", "SubscribedContent-338389Value", 0, t!("без советов и предложений", "no tips and suggestions", ja: "ヒントやおすすめなし", pt: "sem dicas e sugestões", zh: "无提示和建议", es: "sin consejos ni sugerencias", de: "keine Tipps und Vorschläge", fr: "Aucun conseil ni suggestion", tr: "ipucu ve öneri yok", tw: "無提示與建議", uk: "без порад і пропозицій")),
        (r"HKCU\Software\Microsoft\Windows\CurrentVersion\ContentDeliveryManager", "SubscribedContent-353694Value", 0, t!("без предложений в Параметрах", "no suggestions in Settings", ja: "設定のおすすめなし", pt: "sem sugestões nas Configurações", zh: "设置中无建议", es: "sin sugerencias en Configuración", de: "keine Vorschläge in den Einstellungen", fr: "Aucune suggestion dans Paramètres", tr: "Ayarlar'da öneri yok", tw: "設定中無建議", uk: "без пропозицій у Параметрах")),
        (r"HKCU\Software\Microsoft\Windows\CurrentVersion\ContentDeliveryManager", "SubscribedContent-353696Value", 0, t!("без предложений в Параметрах", "no suggestions in Settings", ja: "設定のおすすめなし", pt: "sem sugestões nas Configurações", zh: "设置中无建议", es: "sin sugerencias en Configuración", de: "keine Vorschläge in den Einstellungen", fr: "Aucune suggestion dans Paramètres", tr: "Ayarlar'da öneri yok", tw: "設定中無建議", uk: "без пропозицій у Параметрах")),
        (r"HKCU\Software\Microsoft\Windows\CurrentVersion\ContentDeliveryManager", "RotatingLockScreenOverlayEnabled", 0, t!("без рекламы на экране блокировки", "no ads on the lock screen", ja: "ロック画面の広告なし", pt: "sem anúncios na tela de bloqueio", zh: "锁屏界面无广告", es: "sin anuncios en la pantalla de bloqueo", de: "keine Werbung auf dem Sperrbildschirm", fr: "Aucune publicité sur l’écran de verrouillage", tr: "kilit ekranında reklam yok", tw: "鎖定畫面無廣告", uk: "без реклами на екрані блокування")),
    ]
}

// ---------- optional groups ----------

/// Updater services of non-browser apps; winget updates the apps instead.
fn upd_services() -> Vec<(&'static str, &'static str)> {
    vec![
        ("AdobeARMservice", t!("Обновлятор Adobe Acrobat", "Adobe Acrobat updater", ja: "Adobe Acrobat のアップデーター", pt: "Atualizador do Adobe Acrobat", zh: "Adobe Acrobat 更新程序", es: "actualizador de Adobe Acrobat", de: "Adobe-Acrobat-Updater", fr: "Programme de mise à jour d’Adobe Acrobat", tr: "Adobe Acrobat güncelleyici", tw: "Adobe Acrobat 更新程式", uk: "Засіб оновлення Adobe Acrobat")),
        ("AdobeUpdateService", t!("Обновлятор Adobe", "Adobe updater", ja: "Adobe のアップデーター", pt: "Atualizador da Adobe", zh: "Adobe 更新程序", es: "actualizador de Adobe", de: "Adobe-Updater", fr: "Programme de mise à jour d’Adobe", tr: "Adobe güncelleyici", tw: "Adobe 更新程式", uk: "Засіб оновлення Adobe")),
        ("AGSService", t!("Проверка подлинности Adobe", "Adobe Genuine Software check", ja: "Adobe 正規品チェック", pt: "Verificação de software genuíno da Adobe", zh: "Adobe 正版软件检查", es: "comprobación de software original de Adobe", de: "Adobe-Echtheitsprüfung", fr: "Vérification des logiciels Adobe authentiques", tr: "Adobe Genuine Software kontrolü", tw: "Adobe 正版軟體檢查", uk: "Перевірка автентичності Adobe")),
        ("AGMService", t!("Монитор подлинности Adobe", "Adobe Genuine Monitor", ja: "Adobe 正規品モニター", pt: "Monitor de genuinidade da Adobe", zh: "Adobe 正版监视器", de: "Adobe-Echtheitsüberwachung", fr: "Moniteur Adobe Genuine", tw: "Adobe 正版監視器", uk: "Монітор автентичності Adobe")),
        ("MozillaMaintenance", t!("Обслуживание Mozilla (Firefox обновляется сам, пока запущен)", "Mozilla maintenance (Firefox still updates itself while it runs)", ja: "Mozilla メンテナンス (Firefox は実行中に自身を更新します)", pt: "Manutenção da Mozilla (o Firefox ainda se atualiza enquanto está aberto)", zh: "Mozilla 维护服务（Firefox 运行时仍会自行更新）", es: "mantenimiento de Mozilla (Firefox se sigue actualizando mientras está abierto)", de: "Mozilla-Wartung (Firefox aktualisiert sich selbst, solange er läuft)", fr: "Maintenance Mozilla (Firefox continue de se mettre à jour pendant son exécution)", tr: "Mozilla bakım hizmeti (Firefox çalışırken kendini günceller)", tw: "Mozilla 維護服務（Firefox 執行時仍會自行更新）", uk: "Обслуговування Mozilla (Firefox і далі оновлюється сам, поки запущений)")),
        ("dbupdate", t!("Обновлятор Dropbox", "Dropbox updater", ja: "Dropbox のアップデーター", pt: "Atualizador do Dropbox", zh: "Dropbox 更新程序", es: "actualizador de Dropbox", de: "Dropbox-Updater", fr: "Programme de mise à jour de Dropbox", tr: "Dropbox güncelleyici", tw: "Dropbox 更新程式", uk: "Засіб оновлення Dropbox")),
        ("dbupdatem", t!("Обновлятор Dropbox", "Dropbox updater", ja: "Dropbox のアップデーター", pt: "Atualizador do Dropbox", zh: "Dropbox 更新程序", es: "actualizador de Dropbox", de: "Dropbox-Updater", fr: "Programme de mise à jour de Dropbox", tr: "Dropbox güncelleyici", tw: "Dropbox 更新程式", uk: "Засіб оновлення Dropbox")),
        ("ccleaner", t!("Обновлятор CCleaner", "CCleaner updater", ja: "CCleaner のアップデーター", pt: "Atualizador do CCleaner", zh: "CCleaner 更新程序", es: "actualizador de CCleaner", de: "CCleaner-Updater", fr: "Programme de mise à jour de CCleaner", tr: "CCleaner güncelleyici", tw: "CCleaner 更新程式", uk: "Засіб оновлення CCleaner")),
        ("ccleanerm", t!("Обновлятор CCleaner", "CCleaner updater", ja: "CCleaner のアップデーター", pt: "Atualizador do CCleaner", zh: "CCleaner 更新程序", es: "actualizador de CCleaner", de: "CCleaner-Updater", fr: "Programme de mise à jour de CCleaner", tr: "CCleaner güncelleyici", tw: "CCleaner 更新程式", uk: "Засіб оновлення CCleaner")),
    ]
}

/// Scheduled tasks whose path starts with one of these (case ignored).
const UPD_TASKS: &[&str] = &[
    r"\Adobe Acrobat Update Task",
    r"\AdobeGCInvoker",
    r"\Mozilla\Firefox Background Update",
    r"\Mozilla\Firefox Default Browser Agent",
    r"\DropboxUpdateTaskMachine",
    r"\CCleaner Update",
    r"\CCleanerSkipUAC",
    r"\Opera scheduled Autoupdate",
    r"\Opera GX scheduled Autoupdate",
    r"\Opera scheduled assistant Autoupdate",
    r"\AppleSoftwareUpdate",
    r"\OneDrive Standalone Update Task",
    r"\OneDrive Reporting Task",
    r"\ZoomUpdateTask",
];

const WINGET_TASK: &str = r"\WinRust\Update apps";

/// The activation-watermark fix turns off the licensing tasks behind it (they only restart sppsvc).
const WATERMARK_TASKS: &[&str] = &[
    r"\Microsoft\Windows\SoftwareProtectionPlatform\SvcRestartTask",
    r"\Microsoft\Windows\SoftwareProtectionPlatform\SvcRestartTaskLogon",
    r"\Microsoft\Windows\SoftwareProtectionPlatform\SvcRestartTaskNetwork",
    r"\Microsoft\Windows\SoftwareProtectionPlatform\SvcRestartTaskHeartbeat",
];

/// The services the user's own kill list turns off (their script, integrated as the 'services'
/// group): legacy helpers, telemetry of update flows, printing, search indexing, shadow copies.
fn kill_services() -> Vec<(&'static str, &'static str)> {
    vec![
        ("wmiApSrv", t!("адаптер производительности WMI", "WMI performance adapter", ja: "WMI パフォーマンス アダプター", pt: "adaptador de desempenho do WMI", zh: "WMI 性能适配器", es: "adaptador de rendimiento de WMI", de: "WMI-Leistungsadapter", fr: "adaptateur de performances WMI", tr: "WMI performans bağdaştırıcısı", tw: "WMI 效能介面卡", uk: "адаптер продуктивності WMI")),
        ("TieringEngineService", t!("переслоение данных в Storage Spaces", "Storage Spaces data tiering", ja: "記憶域スペースの階層化", pt: "camadas de dados dos Espaços de Armazenamento", zh: "存储空间的数据分层", es: "niveles de datos de Espacios de almacenamiento", de: "Datenschichtung in Speicherplätzen", fr: "niveaux de données des Espaces de stockage", tr: "Depolama Alanları veri katmanlaması", tw: "儲存空間的資料分層", uk: "розшарування даних у Storage Spaces")),
        ("RpcLocator", t!("устаревший указатель вызовов RPC (NetBIOS)", "legacy RPC Locator (NetBIOS)", ja: "旧式の RPC ロケーター (NetBIOS)", pt: "localizador RPC antigo (NetBIOS)", zh: "旧式 RPC 定位器（NetBIOS）", es: "localizador RPC antiguo (NetBIOS)", de: "veralteter RPC-Locator (NetBIOS)", fr: "localisateur RPC hérité (NetBIOS)", tr: "eski RPC Bulucu (NetBIOS)", tw: "舊式 RPC 定位器 (NetBIOS)", uk: "застарілий локатор RPC (NetBIOS)")),
        ("ALG", t!("шлюз приложений (помощь старым FTP/брандмауэрам)", "Application Layer Gateway (helps old FTP/firewalls)", ja: "アプリケーション層ゲートウェイ (旧 FTP/ファイアウォール補助)", pt: "gateway de camada de aplicação (auxilia FTP/firewalls antigos)", zh: "应用层网关（辅助旧式 FTP/防火墙）", es: "puerta de enlace de capa de aplicación (ayuda a FTP/cortafuegos antiguos)", de: "Anwendungsschichtgateway (hilft altem FTP/firewalls)", fr: "passerelle de couche application (assiste les anciens FTP/pare-feux)", tr: "Uygulama Katmanı Ağ Geçidi (eski FTP/güvenlik duvarı yardımcısı)", tw: "應用程式層閘道（協助舊式 FTP/防火牆）", uk: "шлюз прикладного рівня (допомагає старим FTP/брандмауерам)")),
        ("Spectrum", t!("служба восприятия Windows (смешанная реальность)", "Windows Perception service (mixed reality)", ja: "Windows Perception サービス (Mixed Reality)", pt: "serviço Windows Perception (realidade mista)", zh: "Windows 感知服务（混合现实）", es: "servicio Windows Perception (realidad mixta)", de: "Windows Perception-Dienst (Mixed Reality)", fr: "service Windows Perception (réalité mixte)", tr: "Windows Perception hizmeti (karma gerçeklik)", tw: "Windows 感知服務 (混合實境)", uk: "служба сприйняття Windows (змішана реальність)")),
        ("PerceptionSimulation", t!("симуляция восприятия (тесты гарнитур)", "Perception Simulation (headset testing)", ja: "Perception Simulation (ヘッドセットのテスト)", pt: "simulação de percepção (testes de headsets)", zh: "感知模拟（头戴设备测试）", es: "simulación de percepción (pruebas de cascos)", de: "Wahrnehmungssimulation (Headset-Tests)", fr: "simulation de perception (tests de casques)", tr: "Algı Simülasyonu (kulaklık testleri)", tw: "感知模擬 (頭戴裝置測試)", uk: "симуляція сприйняття (тестування гарнітур)")),
        ("SNMPTRAP", t!("приёмник прерываний SNMP", "SNMP Trap receiver", ja: "SNMP トラップ受信", pt: "receptor de traps SNMP", zh: "SNMP 陷阱接收", es: "receptor de capturas SNMP", de: "SNMP-Trap-Empfänger", fr: "récepteur de pièges SNMP", tr: "SNMP Tuzak alıcısı", tw: "SNMP 告警接收", uk: "приймач переривань SNMP")),
        ("ssh-agent", t!("агент аутентификации OpenSSH (хранение ключей)", "OpenSSH Authentication Agent (key storage)", ja: "OpenSSH 認証エージェント (鍵の保管)", pt: "agente de autenticação OpenSSH (armazenamento de chaves)", zh: "OpenSSH 身份验证代理（密钥保管）", es: "agente de autenticación OpenSSH (almacén de claves)", de: "OpenSSH-Authentifizierungsagent (Schlüsselspeicher)", fr: "agent d'authentification OpenSSH (stockage de clés)", tr: "OpenSSH Kimlik Doğrulama Aracısı (anahtar deposu)", tw: "OpenSSH 驗證代理程式 (金鑰保管)", uk: "агент автентифікації OpenSSH (сховище ключів)")),
        ("DiagnosticsHub.StandardCollector.Service", t!("сборщик данных Diagnostic Hub (отладка в VS)", "Diagnostic Hub collector (VS debugging)", ja: "Diagnostic Hub コレクター (VS デバッグ)", pt: "coletor do Diagnostic Hub (depuração no VS)", zh: "Diagnostic Hub 数据收集器（VS 调试）", es: "colector de Diagnostic Hub (depuración en VS)", de: "Diagnostic-Hub-Sammler (VS-Debugging)", fr: "collecteur Diagnostic Hub (débogage VS)", tr: "Diagnostic Hub toplayıcısı (VS hata ayıklama)", tw: "Diagnostic Hub 收集器 (VS 偵錯)", uk: "збирач даних Diagnostic Hub (налагодження у VS)")),
        ("MSDTC", t!("координатор распределённых транзакций", "Distributed Transaction Coordinator", ja: "分散トランザクション コーディネーター", pt: "coordenador de transações distribuídas", zh: "分布式事务协调器", es: "coordinador de transacciones distribuidas", de: "Koordinator für verteilte Transaktionen", fr: "coordonnateur de transactions distribuées", tr: "Dağıtılmış İşlem Düzenleyicisi", tw: "分散式交易協調器", uk: "координатор розподілених транзакцій")),
        ("DoSvc", t!("оптимизация доставки (раздача обновлений P2P)", "Delivery Optimization (P2P update sharing)", ja: "配信の最適化 (P2P 更新共有)", pt: "Otimização de Entrega (compartilhamento P2P de atualizações)", zh: "传递优化（P2P 分发更新）", es: "Optimización de distribución (compartir actualizaciones P2P)", de: "Übermittlungsoptimierung (P2P-Update-Sharing)", fr: "optimisation de la distribution (partage P2P des mises à jour)", tr: "Teslimat İyileştirmesi (P2P güncelleme paylaşımı)", tw: "傳遞最佳化 (P2P 更新共用)", uk: "оптимізація доставки (P2P-роздача оновлень)")),
        ("Fax", t!("факс", "Fax", ja: "FAX", pt: "Fax", zh: "传真", fr: "Télécopie", tr: "Faks", tw: "傳真", uk: "Факс")),
        ("Spooler", t!("диспетчер печати: печать и печать в PDF", "Print Spooler: printing and print-to-PDF", ja: "印刷スプーラー: 印刷と PDF への印刷", pt: "spooler de impressão: impressão e imprimir em PDF", zh: "打印后台处理程序：打印和打印为 PDF", es: "colaborador de impresión: imprimir y imprimir en PDF", de: "Druckwarteschlange: Drucken und PDF-Druck", fr: "spouleur d'impression : impression et impression PDF", tr: "Yazdırma Kuyruğu: yazdırma ve PDF'ye yazdırma", tw: "列印多工緩衝處理器：列印與列印成 PDF", uk: "диспетчер друку: друк і друк у PDF")),
        ("PrintNotify", t!("уведомления и расширения принтеров", "Printer Extensions and Notifications", ja: "プリンターの拡張と通知", pt: "extensões e notificações de impressoras", zh: "打印机扩展和通知", es: "extensiones y notificaciones de impresoras", de: "Druckererweiterungen und -benachrichtigungen", fr: "extensions et notifications d'imprimantes", tr: "Yazıcı Uzantıları ve Bildirimleri", tw: "印表機延伸與通知", uk: "розширення й повідомлення принтерів")),
        ("VSS", t!("теневое копирование: точки восстановления и предыдущие версии", "Volume Shadow Copy: restore points and previous versions", ja: "ボリューム シャドウ コピー: 復元ポイントと以前のバージョン", pt: "VSS: pontos de restauração e versões anteriores", zh: "卷影复制：还原点和以前的版本", es: "VSS: puntos de restauración y versiones anteriores", de: "Volumeschattenkopie: Wiederherstellungspunkte und frühere Versionen", fr: "VSS : points de restauration et versions précédentes", tr: "Birim Gölge Kopyası: kurtarma noktaları ve önceki sürümler", tw: "磁碟區陰影複製：還原點與以前的版本", uk: "тіньове копіювання: точки відновлення й попередні версії")),
        ("WSearch", t!("индексирование Windows (поиск в меню Пуск)", "Windows Search (indexing for Start menu search)", ja: "Windows Search (スタート メニュー検索のインデックス)", pt: "Windows Search (índice para a pesquisa do menu Iniciar)", zh: "Windows 搜索（为开始菜单搜索建立索引）", es: "Windows Search (índice para la búsqueda del menú Inicio)", de: "Windows-Suche (Indizierung für die Startmenüsuche)", fr: "Windows Search (indexation de la recherche du menu Démarrer)", tr: "Windows Search (Başlat menüsü araması için dizinleme)", tw: "Windows 搜尋 (開始功能表搜尋的索引)", uk: "пошук Windows (індексація для пошуку в меню «Пуск»)")),
        ("SysMain", t!("Superfetch/предзагрузка (на SSD обычно не нужен)", "Superfetch/prefetch (rarely needed on an SSD)", ja: "Superfetch/プリフェッチ (SSD では通常不要)", pt: "Superfetch/prefetch (raramente necessário em SSD)", zh: "Superfetch/预取（SSD 上通常不需要）", es: "Superfetch/prefetch (rara vez necesario en SSD)", de: "Superfetch/Prefetch (auf SSD selten nötig)", fr: "Superfetch/préchargement (rarement nécessaire sur SSD)", tr: "Superfetch/ön yükleme (SSD'de genelde gereksiz)", tw: "Superfetch/預先擷取 (SSD 上通常不需要)", uk: "Superfetch/передзавантаження (на SSD зазвичай не потрібне)")),
        ("vds", t!("виртуальные диски: управлению дисками нужны они", "Virtual Disk: Disk Management needs it", ja: "仮想ディスク: ディスクの管理に必要", pt: "disco virtual: o Gerenciamento de Discos precisa dele", zh: "虚拟磁盘：磁盘管理需要它", es: "disco virtual: la Administración de discos lo necesita", de: "Virtueller Datenträger: Disk Management braucht ihn", fr: "disque virtuel : la Gestion des disques en a besoin", tr: "Sanal Disk: Disk Yönetimi buna ihtiyaç duyar", tw: "虛擬磁碟：磁碟管理需要它", uk: "віртуальні диски: керуванню дисками потрібен він")),
        ("GameInputSvc", t!("служба ввода Game Input", "Game Input service", ja: "Game Input サービス", pt: "serviço Game Input", zh: "Game Input 服务", es: "servicio Game Input", de: "Game Input-Dienst", fr: "service Game Input", tr: "Game Input hizmeti", tw: "Game Input 服務", uk: "служба Game Input")),
        ("PerfHost", t!("узел счётчиков производительности", "Performance Counter Host", ja: "パフォーマンス カウンター ホスト", pt: "host de contadores de desempenho", zh: "性能计数器主机", es: "host de contadores de rendimiento", de: "Host für Leistungsindikatoren", fr: "hôte des compteurs de performance", tr: "Performans Sayacı Ana Bilgisayarı", tw: "效能計數器主機", uk: "хост лічильників продуктивності")),
        ("edgeupdate", t!("фоновый обновлятор Edge", "Edge background updater", ja: "Edge のバックグラウンド更新", pt: "atualizador em segundo plano do Edge", zh: "Edge 后台更新程序", es: "actualizador en segundo plano de Edge", de: "Edge-Hintergrundaktualisierung", fr: "programme de mise à jour Edge en arrière-plan", tr: "Edge arka plan güncelleyicisi", tw: "Edge 背景更新程式", uk: "фоновий оновлювач Edge")),
        ("edgeupdatem", t!("фоновый обновлятор Edge", "Edge background updater", ja: "Edge のバックグラウンド更新", pt: "atualizador em segundo plano do Edge", zh: "Edge 后台更新程序", es: "actualizador en segundo plano de Edge", de: "Edge-Hintergrundaktualisierung", fr: "programme de mise à jour Edge en arrière-plan", tr: "Edge arka plan güncelleyicisi", tw: "Edge 背景更新程式", uk: "фоновий оновлювач Edge")),
    ]
}

/// The two licensing services the watermark fix stops (their only work is activation nagging).
fn watermark_services() -> Vec<(&'static str, &'static str)> {
    vec![
        ("LicenseManager", t!("лицензии Microsoft Store", "Microsoft Store licensing", ja: "Microsoft Store のライセンス", pt: "licenças da Microsoft Store", zh: "Microsoft Store 许可", es: "licencias de Microsoft Store", de: "Microsoft Store-Lizenzierung", fr: "licences du Microsoft Store", tr: "Microsoft Store lisansları", tw: "Microsoft Store 授權", uk: "ліцензії Microsoft Store")),
        ("sppsvc", t!("защита программного обеспечения: активация и проверка лицензий", "Software Protection: activation and license checks", ja: "ソフトウェア保護: ライセンス認証と確認", pt: "proteção de software: ativação e verificações de licença", zh: "软件保护：激活和许可检查", es: "protección de software: activación y comprobaciones de licencia", de: "Software-Schutz: Aktivierung und Lizenzprüfungen", fr: "protection logicielle : activation et vérifications de licence", tr: "Yazılım Koruma: etkinleştirme ve lisans denetimleri", tw: "軟體保護：啟用與授權檢查", uk: "захист програмного забезпечення: активація й перевірка ліцензій")),
    ]
}

/// Registry policies of the watermark fix. HKCU one paints the desktop; HKLM two hush the notifications.
fn watermark_regs() -> Vec<(&'static str, &'static str, u32, &'static str)> {
    vec![
        (r"HKCU\Control Panel\Desktop", "PaintDesktopVersion", 0, t!("надпись «Активируйте Windows» на рабочем столе", "the 'Activate Windows' text on the desktop", ja: "デスクトップの「Windows のライセンス認証」の文字", pt: "o texto 'Ativar Windows' na área de trabalho", zh: "桌面上的“激活 Windows”字样", es: "el texto 'Activar Windows' en el escritorio", de: "der Text „Windows aktivieren“ auf dem Desktop", fr: "le texte « Activer Windows » sur le bureau", tr: "masaüstündeki 'Windows'u Etkinleştir' yazısı", tw: "桌面上的「啟用 Windows」字樣", uk: "напис «Активуйте Windows» на робочому столі")),
        (r"HKLM\SOFTWARE\Microsoft\Windows NT\CurrentVersion\SoftwareProtectionPlatform\Activation", "NotificationDisabled", 1, t!("уведомления об активации", "activation notifications", ja: "ライセンス認証の通知", pt: "notificações de ativação", zh: "激活通知", es: "notificaciones de activación", de: "Aktivierungsbenachrichtigungen", fr: "notifications d'activation", tr: "etkinleştirme bildirimleri", tw: "啟用通知", uk: "повідомлення про активацію")),
        (r"HKLM\SOFTWARE\Microsoft\Windows NT\CurrentVersion\SoftwareProtectionPlatform", "Manual", 1, t!("напоминания о лицензии", "license reminders", ja: "ライセンスのリマインダー", pt: "lembretes de licença", zh: "许可提醒", es: "recordatorios de licencia", de: "Lizenz-Erinnerungen", fr: "rappels de licence", tr: "lisans anımsatıcıları", tw: "授權提醒", uk: "нагадування про ліцензію")),
    ]
}

/// Fast startup: the DWORD beside the hibernation switch.
const POWER_KEY: &str = r"HKLM\SYSTEM\CurrentControlSet\Control\Session Manager\Power";

fn hibernate_regs() -> Vec<(&'static str, &'static str, u32, &'static str)> {
    vec![
        (POWER_KEY, "HiberbootEnabled", 1, t!("быстрый запуск", "fast startup", ja: "高速スタートアップ", pt: "inicialização rápida", zh: "快速启动", es: "inicio rápido", de: "Schnellstart", fr: "démarrage rapide", tr: "hızlı başlangıç", tw: "快速啟動", uk: "швидкий запуск")),
    ]
}

const DEF_PROCS: &[&str] = &["cargo.exe", "rustc.exe"];

const HOSTS_BEGIN: &str = "# >>> WinRust DNS block >>>";
const HOSTS_END: &str = "# <<< WinRust DNS block <<<";

/// Ad and tracker hosts. No Microsoft domains: Defender reports hosts entries for them as SettingsModifier:Win32/HostsFileHijack.
const BLOCK: &[&str] = &[
    "doubleclick.net", "ad.doubleclick.net", "static.doubleclick.net", "stats.g.doubleclick.net", "googleads.g.doubleclick.net",
    "pubads.g.doubleclick.net", "securepubads.g.doubleclick.net", "cm.g.doubleclick.net", "googleadservices.com", "www.googleadservices.com",
    "pagead2.googlesyndication.com", "tpc.googlesyndication.com", "adservice.google.com", "partner.googleadservices.com",
    "google-analytics.com", "www.google-analytics.com", "ssl.google-analytics.com", "analytics.google.com", "googletagservices.com",
    "www.googletagservices.com", "app-measurement.com", "adnxs.com", "ib.adnxs.com", "secure.adnxs.com", "acdn.adnxs.com",
    "ads.yahoo.com", "analytics.yahoo.com", "advertising.com", "ads.pubmatic.com", "image6.pubmatic.com", "simage2.pubmatic.com",
    "ads.rubiconproject.com", "fastlane.rubiconproject.com", "pixel.rubiconproject.com", "openx.net", "us-ads.openx.net",
    "rtb.openx.net", "criteo.com", "static.criteo.net", "bidder.criteo.com", "dis.criteo.com", "taboola.com", "cdn.taboola.com",
    "trc.taboola.com", "outbrain.com", "widgets.outbrain.com", "log.outbrain.com", "amazon-adsystem.com", "aax.amazon-adsystem.com",
    "c.amazon-adsystem.com", "s.amazon-adsystem.com", "adsrvr.org", "match.adsrvr.org", "insight.adsrvr.org", "casalemedia.com",
    "as.casalemedia.com", "smartadserver.com", "www.smartadserver.com", "moatads.com", "z.moatads.com", "px.moatads.com",
    "scorecardresearch.com", "sb.scorecardresearch.com", "b.scorecardresearch.com", "quantserve.com", "pixel.quantserve.com",
    "quantcount.com", "hotjar.com", "static.hotjar.com", "script.hotjar.com", "vars.hotjar.com", "mouseflow.com", "cdn.mouseflow.com",
    "crazyegg.com", "script.crazyegg.com", "mixpanel.com", "api.mixpanel.com", "cdn.mxpnl.com", "segment.io", "api.segment.io",
    "cdn.segment.com", "amplitude.com", "api.amplitude.com", "api2.amplitude.com", "branch.io", "api2.branch.io", "app.adjust.com",
    "adjust.com", "appsflyer.com", "t.appsflyer.com", "inapps.appsflyer.com", "adcolony.com", "ads30.adcolony.com", "unityads.unity3d.com",
    "auction.unityads.unity3d.com", "applovin.com", "ms.applovin.com", "rt.applovin.com", "mopub.com", "ads.mopub.com", "inmobi.com",
    "chartboost.com", "live.chartboost.com", "vungle.com", "api.vungle.com", "yieldmo.com", "sharethrough.com", "btlr.sharethrough.com",
    "33across.com", "ssc.33across.com", "media.net", "contextual.media.net", "zedo.com", "revcontent.com", "trends.revcontent.com",
    "mgid.com", "servicer.mgid.com", "propellerads.com", "popads.net", "popcash.net", "exoclick.com", "syndication.exoclick.com",
    "adform.net", "track.adform.net", "serving-sys.com", "bs.serving-sys.com", "flashtalking.com", "servedby.flashtalking.com",
    "bluekai.com", "tags.bluekai.com", "krxd.net", "cdn.krxd.net", "demdex.net", "dpm.demdex.net", "everesttech.net",
    "omtrdc.net", "2o7.net", "tapad.com", "addthis.com", "s7.addthis.com", "sharethis.com", "w.sharethis.com", "ads.tiktok.com",
    "analytics.tiktok.com", "ads-api.tiktok.com", "an.facebook.com", "pixel.facebook.com", "ads.linkedin.com", "px.ads.linkedin.com",
    "ads.twitter.com", "static.ads-twitter.com", "ads-api.twitter.com", "analytics.twitter.com", "ads.reddit.com", "events.reddit.com",
    "ads.pinterest.com", "ct.pinterest.com", "an.yandex.ru", "mc.yandex.ru", "adfox.yandex.ru", "ads.adfox.ru", "top-fwz1.mail.ru",
    "ad.mail.ru", "rs.mail.ru", "counter.yadro.ru", "ssp.rambler.ru", "kraken.rambler.ru",
];

#[derive(Clone, Copy, PartialEq, Debug)]
enum Group {
    Base,
    Updaters,
    Defender,
    Ntfs,
    Dns,
    Background,
    Vbs,
    SvcKill,
    Hibernate,
    Watermark,
}

impl Group {
    fn parse(s: &str) -> Option<Group> {
        Some(match s {
            "updaters" => Group::Updaters,
            "defender" => Group::Defender,
            "ntfs" => Group::Ntfs,
            "dns" => Group::Dns,
            "background" => Group::Background,
            "vbs" => Group::Vbs,
            "services" => Group::SvcKill,
            "hibernate" => Group::Hibernate,
            "watermark" => Group::Watermark,
            _ => return None,
        })
    }
    fn file(self) -> &'static str {
        match self {
            Group::Base => "undo.txt",
            Group::Updaters => "undo-updaters.txt",
            Group::Defender => "undo-defender.txt",
            Group::Ntfs => "undo-ntfs.txt",
            Group::Dns => "undo-dns.txt",
            Group::Background => "undo-background.txt",
            Group::Vbs => "undo-vbs.txt",
            Group::SvcKill => "undo-services.txt",
            Group::Hibernate => "undo-hibernate.txt",
            Group::Watermark => "undo-watermark.txt",
        }
    }
}

fn run(prog: &str, args: &[&str]) -> (bool, String) {
    match Command::new(prog).args(args).output() {
        Ok(o) => (o.status.success(), String::from_utf8_lossy(&o.stdout).into_owned()),
        Err(e) => (false, e.to_string()),
    }
}

fn ps(script: &str) -> (bool, String) {
    // -ErrorAction does not cover a missing cmdlet: without this the script goes on and exits 0
    let script = format!("$ErrorActionPreference='Stop'; {script}");
    run("powershell.exe", &["-NoProfile", "-NonInteractive", "-Command", &script])
}

/// A PowerShell single-quoted string.
fn psq(s: &str) -> String {
    format!("'{}'", s.replace('\'', "''"))
}

/// Current start mode as `sc config` spells it. None = service missing, or boot/system driver (never touched).
fn start_mode(svc: &str) -> Option<&'static str> {
    winrust_common::svc::start_mode(svc)
}

#[derive(Debug, PartialEq)]
enum Val {
    Missing,
    Dword(u32),
    Other, // a value of another type: not ours to overwrite
}

/// The value now, read natively; HKCU = the signed-in user's (see `reg::user_path`).
fn reg_val(key: &str, value: &str) -> Val {
    let key = reg::user_path(key);
    match reg::get_dword(&key, value) {
        Some(d) => Val::Dword(d),
        None if reg::exists(&key, Some(value)) => Val::Other,
        None => Val::Missing,
    }
}

fn reg_set(key: &str, value: &str, data: u32) -> bool {
    reg::set_dword(&reg::user_path(key), value, data)
}

fn undo_path(g: Group) -> PathBuf {
    PathBuf::from(env::var("ProgramData").unwrap_or_else(|_| r"C:\ProgramData".into())).join("winrust-debloat").join(g.file())
}

fn hosts_path() -> PathBuf {
    PathBuf::from(env::var("SystemRoot").unwrap_or_else(|_| r"C:\Windows".into())).join(r"System32\drivers\etc\hosts")
}

/// Task paths (`\Folder\Name`) from `schtasks /query /fo csv /nh`: the first column, quoted.
fn parse_task_names(csv: &str) -> Vec<String> {
    let mut v: Vec<String> = csv.lines().filter_map(|l| l.strip_prefix('"')?.split('"').next().map(str::to_string)).filter(|n| n.starts_with('\\')).collect();
    v.dedup();
    v
}

fn updater_tasks() -> Vec<String> {
    let (_, out) = run("schtasks.exe", &["/query", "/fo", "csv", "/nh"]);
    parse_task_names(&out).into_iter().filter(|n| UPD_TASKS.iter().any(|p| n.to_lowercase().starts_with(&p.to_lowercase()))).collect()
}

/// The task's own Enabled flag (inside <Settings>; triggers carry their own flags).
fn task_enabled(name: &str) -> Option<bool> {
    let (ok, xml) = run("schtasks.exe", &["/query", "/tn", name, "/xml"]);
    if !ok {
        return None;
    }
    let settings = xml.split("<Settings>").nth(1)?.split("</Settings>").next()?;
    Some(!settings.contains("<Enabled>false</Enabled>"))
}

fn has_winget() -> bool {
    run("where.exe", &["winget"]).0
}

/// Folders where a build or a game reads thousands of files: caches of cargo, rustup, npm, pip, NuGet, and game libraries.
fn defender_paths() -> Vec<String> {
    let mut v = vec![];
    if let Some(home) = env::var_os("USERPROFILE").map(PathBuf::from) {
        for d in [".cargo", ".rustup", r".nuget\packages", r".gradle\caches", r".m2\repository"] {
            v.push(home.join(d));
        }
    }
    if let Some(la) = env::var_os("LOCALAPPDATA").map(PathBuf::from) {
        v.push(la.join("npm-cache"));
        v.push(la.join(r"pip\cache"));
        v.push(la.join(r"Yarn\Cache"));
        v.push(la.join(r"pnpm\store"));
    }
    if let Some(pf) = env::var_os("ProgramFiles").map(PathBuf::from) {
        v.push(pf.join("Epic Games"));
    }
    v.extend(steam_libraries());
    // SteamPath is stored with forward slashes and in lower case: one spelling per folder
    let mut seen = std::collections::HashSet::new();
    v.into_iter().filter(|p| p.is_dir()).map(|p| p.display().to_string().replace('/', "\\")).filter(|p| seen.insert(p.to_lowercase())).collect()
}

fn steam_libraries() -> Vec<PathBuf> {
    let Some(root) = reg::get_text(&reg::user_path(r"HKCU\Software\Valve\Steam"), "SteamPath") else { return vec![] };
    let root = root.as_str();
    let vdf = fs::read_to_string(Path::new(root).join(r"steamapps\libraryfolders.vdf")).unwrap_or_default();
    let mut libs = vec![PathBuf::from(root)];
    libs.extend(parse_vdf_paths(&vdf).into_iter().map(PathBuf::from));
    libs.into_iter().map(|l| l.join(r"steamapps\common")).collect()
}

/// `"path"             "D:\\SteamLibrary"` lines of libraryfolders.vdf (backslashes are escaped there).
fn parse_vdf_paths(vdf: &str) -> Vec<String> {
    vdf.lines()
        .filter_map(|l| {
            let f: Vec<&str> = l.split('"').collect();
            (f.len() >= 4 && f[1] == "path").then(|| f[3].replace(r"\\", r"\"))
        })
        .collect()
}

/// Current Defender exclusions (paths and processes), lower case. Err when Defender is not running (another antivirus).
fn defender_exclusions() -> Result<Vec<String>, String> {
    let (ok, out) = ps("$p=Get-MpPreference -ErrorAction Stop; $p.ExclusionPath; $p.ExclusionProcess");
    if !ok {
        return Err(t!("Microsoft Defender здесь не активен (другой антивирус?): исключать нечего", "Microsoft Defender is not active here (another antivirus?): nothing to exclude", ja: "ここでは Microsoft Defender が動作していません (別のウイルス対策ソフト?)。除外するものはありません", pt: "O Microsoft Defender não está ativo aqui (outro antivírus?): nada a excluir", zh: "此处 Microsoft Defender 未启用（装了其他杀毒软件？）：没有可添加的排除项", es: "Microsoft Defender no está activo aquí (¿otro antivirus?): no hay nada que excluir", de: "Microsoft Defender ist hier nicht aktiv (anderes Antivirenprogramm?): nichts auszuschließen", fr: "Microsoft Defender n’est pas actif ici (un autre antivirus ?) : rien à exclure", tr: "Microsoft Defender burada etkin değil (başka antivirüs mü var?): istisna eklenecek bir şey yok", tw: "Microsoft Defender 在此未啟用（是否安裝了其他防毒軟體？）：無項目可排除", uk: "Microsoft Defender тут не активний (інший антивірус?): виключати нічого").into());
    }
    Ok(out.lines().map(|l| l.trim().to_lowercase()).filter(|l| !l.is_empty()).collect())
}

/// hosts may be in any code page: read and written one char per byte, so nothing of the user's is lost.
fn read_hosts(path: &Path) -> io::Result<String> {
    Ok(fs::read(path)?.into_iter().map(char::from).collect())
}

fn write_hosts(path: &Path, text: &str) -> io::Result<()> {
    fs::write(path, text.chars().map(|c| c as u8).collect::<Vec<u8>>())
}

fn hosts_block() -> String {
    let mut s = format!("{HOSTS_BEGIN}\r\n");
    for d in BLOCK {
        s += &format!("0.0.0.0 {d}\r\n");
    }
    s + HOSTS_END + "\r\n"
}

/// The hosts text without our block (and without the empty line we put before it).
fn strip_block(text: &str) -> String {
    let (Some(a), Some(b)) = (text.find(HOSTS_BEGIN), text.find(HOSTS_END)) else { return text.to_string() };
    if b < a {
        return text.to_string();
    }
    let mut end = b + HOSTS_END.len();
    let rest = &text[end..];
    end += if rest.starts_with("\r\n") { 2 } else { rest.starts_with('\n') as usize };
    let head = text[..a].trim_end_matches(['\r', '\n']);
    let tail = &text[end..];
    if head.is_empty() { tail.to_string() } else { format!("{head}\r\n{tail}") }
}

fn plan(g: Group) {
    println!("{}", t!("Пробный запуск: ничего не изменяется. Добавьте --apply (нужны права администратора), чтобы применить, или --undo, чтобы откатить.\n", "Dry run: nothing is changed. Add --apply (admin) to do it, --undo to revert.\n", ja: "ドライ ラン: 何も変更されません。--apply (管理者) で適用、--undo で元に戻します。\n", pt: "Simulação: nada é alterado. Adicione --apply (admin) para aplicar ou --undo para reverter.\n", zh: "试运行：不会更改任何内容。加上 --apply（管理员）即可应用，--undo 则回滚。\n", es: "Simulación: no se cambia nada. Agrega --apply (administrador) para hacerlo, --undo para revertirlo.\n", de: "Testlauf: Es wird nichts geändert. Mit --apply (Administrator) ausführen, mit --undo zurücksetzen.\n", fr: "Simulation : aucune modification. Ajoutez --apply (administrateur) pour appliquer, --undo pour annuler.\n", tr: "Deneme: hiçbir şey değişmez. Uygulamak için --apply (yönetici), geri almak için --undo ekle.\n", tw: "模擬執行：不會變更任何項目。請加上 --apply（系統管理員）以套用，或加上 --undo 以還原。\n", uk: "Пробний запуск: нічого не змінюється. Додайте --apply (адміністратор), щоб застосувати, або --undo, щоб скасувати.\n"));
    let (svcs, regs): (Vec<(&str, &str)>, Vec<(&str, &str, u32, &str)>) = match g {
        Group::Base => (services(), regs()),
        Group::Updaters => (upd_services(), vec![]),
        Group::Ntfs => (vec![], ntfs_regs()),
        Group::Background => (vec![], bg_regs()),
        Group::Vbs => (vec![], vbs_regs()),
        Group::SvcKill => (kill_services(), vec![]),
        Group::Hibernate => (vec![], hibernate_regs()),
        Group::Watermark => (watermark_services(), watermark_regs()),
        _ => (vec![], vec![]),
    };
    for (svc, why) in svcs {
        match start_mode(svc) {
            None => println!("{}", tf!("  служба {0:<18} отсутствует", "  service {0:<18} not present", ja: "  サービス {0:<18} が見つかりません", pt: "  serviço {0:<18} não existe", zh: "  服务 {0:<18} 不存在", es: "  servicio {0:<18} no existe", de: "  Dienst     {0:<18} nicht vorhanden", fr: "  service {0 :<18} absent", tr: "  hizmet {0:<18} mevcut değil", tw: "  服務    {0:<18} 不存在", uk: "  служба {0:<18} відсутня", svc)),
            Some("disabled") => println!("{}", tf!("  служба {0:<18} уже отключена", "  service {0:<18} already disabled", ja: "  サービス {0:<18} はすでに無効です", pt: "  serviço {0:<18} já está desativado", zh: "  服务 {0:<18} 已禁用", es: "  servicio {0:<18} ya deshabilitado", de: "  Dienst     {0:<18} bereits deaktiviert", fr: "  service {0 :<18} déjà désactivé", tr: "  hizmet {0:<18} zaten kapalı", tw: "  服務    {0:<18} 已停用", uk: "  служба {0:<18} уже вимкнена", svc)),
            Some(m) => println!("{}", tf!("  служба {0:<18} {1} -> disabled   ({2})", "  service {0:<18} {1} -> disabled   ({2})", ja: "  サービス {0:<18} {1} -> disabled   ({2})", pt: "  serviço {0:<18} {1} -> disabled   ({2})", zh: "  服务 {0:<18} {1} -> disabled   ({2})", es: "  servicio {0:<18} {1} -> deshabilitado   ({2})", de: "  Dienst     {0:<18} {1} -> disabled   ({2})", fr: "  service {0 :<18} {1} -> désactivé   ({2})", tr: "  hizmet {0:<18} {1} -> kapalı   ({2})", tw: "  服務    {0:<18} {1} -> disabled   ({2})", uk: "  служба {0:<18} {1} -> вимкнено   ({2})", svc, m, why)),
        }
    }
    for (key, value, data, why) in regs {
        let state = match reg_val(key, value) {
            Val::Dword(d) if d == data => t!("уже установлено", "already set", ja: "設定済み", pt: "já definido", zh: "已设置", es: "ya establecido", de: "bereits gesetzt", fr: "déjà configuré", tr: "zaten ayarlı", tw: "已設定", uk: "уже встановлено").to_string(),
            Val::Dword(d) => tf!("{d} -> {data}", "{d} -> {data}", ja: "{d} -> {data}", pt: "{d} -> {data}", zh: "{d} -> {data}", tw: "{d} -> {data}", uk: "{d} -> {data}"),
            Val::Missing => tf!("(нет) -> {data}", "(none) -> {data}", ja: "(なし) -> {data}", pt: "(nenhum) -> {data}", zh: "（无） -> {data}", es: "(nada) -> {data}", de: "(keine) -> {data}", fr: "(aucun) -> {data}", tr: "(yok) -> {data}", tw: "（無） -> {data}", uk: "(немає) -> {data}"),
            Val::Other => t!("не DWORD, не трогаем", "not a DWORD, left alone", ja: "DWORD ではないため変更しません", pt: "não é DWORD, mantido", zh: "不是 DWORD，保持不变", es: "no es un DWORD, se deja como está", de: "kein DWORD, bleibt unverändert", fr: "n’est pas un DWORD, laissé inchangé", tr: "DWORD değil, dokunulmadı", tw: "非 DWORD 類型，保持不變", uk: "не DWORD, не чіпаємо").into(),
        };
        println!("{}", tf!("  политика  {0:<34} {1}   ({2})", "  policy  {0:<34} {1}   ({2})", ja: "  ポリシー  {0:<34} {1}   ({2})", pt: "  política  {0:<34} {1}   ({2})", zh: "  策略    {0:<34} {1}   ({2})", es: "  directiva {0:<34} {1}   ({2})", de: "  Richtlinie {0:<34} {1}   ({2})", fr: "  stratégie  {0 :<34} {1}   ({2})", tr: "  ilke    {0:<34} {1}   ({2})", tw: "  原則    {0:<34} {1}   ({2})", uk: "  політика  {0:<34} {1}   ({2})", value, state, why));
    }
    match g {
        Group::Updaters => {
            for t in updater_tasks() {
                println!("{}", tf!("  задача  {0}   -> disabled", "  task    {0}   -> disabled", ja: "  タスク  {0}   -> disabled", pt: "  tarefa  {0}   -> disabled", zh: "  任务    {0}   -> disabled", es: "  tarea   {0}   -> deshabilitada", de: "  Aufgabe    {0}   -> disabled", fr: "  tâche    {0}   -> désactivée", tr: "  görev   {0}   -> kapalı", tw: "  工作    {0}   -> disabled", uk: "  завдання  {0}   -> вимкнено", t));
            }
            let winget = if has_winget() {
                t!("еженедельно winget upgrade --all", "weekly winget upgrade --all", ja: "毎週 winget upgrade --all", pt: "semanalmente winget upgrade --all", zh: "每周 winget upgrade --all", es: "winget upgrade --all semanal", de: "wöchentlich winget upgrade --all", fr: "mise à jour hebdomadaire avec winget upgrade --all", tr: "haftalık winget upgrade --all", tw: "每週執行 winget upgrade --all", uk: "щотижнево winget upgrade --all")
            } else {
                t!("пропущено: winget не установлен", "skipped: winget is not installed", ja: "スキップ: winget がインストールされていません", pt: "ignorado: o winget não está instalado", zh: "跳过：未安装 winget", es: "omitido: winget no está instalado", de: "übersprungen: winget ist nicht installiert", fr: "ignoré : winget n’est pas installé", tr: "atlandı: winget yüklü değil", tw: "已略過：未安裝 winget", uk: "пропущено: winget не встановлено")
            };
            println!("{}", tf!("  задача  {0}   {1}", "  task    {0}   {1}", ja: "  タスク  {0}   {1}", pt: "  tarefa  {0}   {1}", zh: "  任务    {0}   {1}", es: "  tarea   {0}   {1}", de: "  Aufgabe    {0}   {1}", fr: "  tâche    {0}   {1}", tr: "  görev   {0}   {1}", tw: "  工作    {0}   {1}", uk: "  завдання  {0}   {1}", WINGET_TASK, winget));
        }
        Group::Defender => {
            for p in defender_paths() {
                println!("{}", tf!("  исключить {0}", "  exclude {0}", ja: "  除外 {0}", pt: "  excluir {0}", zh: "  排除 {0}", es: "  excluir {0}", de: "  Ausschluss {0}", fr: "  exclusion {0}", tr: "  istisna {0}", tw: "  排除 {0}", uk: "  виключити {0}", p));
            }
            for p in DEF_PROCS {
                println!("{}", tf!("  исключить процесс {0}", "  exclude process {0}", ja: "  除外プロセス {0}", pt: "  excluir processo {0}", zh: "  排除进程 {0}", es: "  excluir proceso {0}", de: "  Ausschluss Prozess {0}", fr: "  exclusion du processus {0}", tr: "  işlem istisnası {0}", tw: "  排除處理程序 {0}", uk: "  виключити процес {0}", p));
            }
        }
        Group::Dns => println!("{}", tf!("  hosts   {0} рекламных и следящих доменов -> 0.0.0.0", "  hosts   {0} ad/tracker domains -> 0.0.0.0", ja: "  hosts   {0} 個の広告・トラッカー ドメイン -> 0.0.0.0", pt: "  hosts   {0} domínios de anúncios e rastreadores -> 0.0.0.0", zh: "  hosts   {0} 个广告和跟踪域名 -> 0.0.0.0", es: "  hosts   {0} dominios de anuncios/rastreo -> 0.0.0.0", de: "  hosts      {0} Werbe-/Tracker-Domains -> 0.0.0.0", fr: "  hosts   {0} domaines publicitaires/de suivi -> 0.0.0.0", tr: "  hosts   {0} reklam/izleyici alan adı -> 0.0.0.0", tw: "  hosts   {0} 個廣告與追蹤網域 -> 0.0.0.0", uk: "  hosts   {0} рекламних і стежних доменів -> 0.0.0.0", BLOCK.len())),
        Group::SvcKill => {
            println!("{}", tf!("  Edge обновлятор: {0} процессов остановить, папка {1} удалена (без восстановления)", "  Edge updater: {0} processes to stop, the {1} folder deleted (no restore)", ja: "  Edge アップデーター: {0} 個のプロセスを停止、フォルダー {1} を削除 (復元なし)", pt: "  atualizador do Edge: {0} processos a parar, pasta {1} apagada (sem restauração)", zh: "  Edge 更新程序：停止 {0} 个进程，删除文件夹 {1}（不还原）", es: "  actualizador de Edge: {0} procesos que se detienen, carpeta {1} borrada (sin restaurar)", de: "  Edge-Updater: {0} Prozesse werden beendet, Ordner {1} gelöscht (keine Wiederherstellung)", fr: "  mise à jour d'Edge : {0} processus arrêtés, dossier {1} supprimé (sans restauration)", tr: "  Edge güncelleyici: {0} işlem durdurulur, {1} klasörü silinir (geri yüklenmez)", tw: "  Edge 更新程式：停止 {0} 個處理程序，刪除資料夾 {1}（不還原）", uk: "  оновлювач Edge: {0} процесів зупинити, теку {1} видалено (без відновлення)", edge_update_exes().len(), edge_update_dir().display()));
        }
        Group::Hibernate => {
            println!("{}", t!("  спящий режим и быстрый запуск -> вкл, кнопка питания -> спящий режим, ярлык Hibernate.lnk (Ctrl+Alt+H) на рабочем столе", "  hibernation and fast startup -> on, the power button -> hibernate, a Hibernate.lnk shortcut (Ctrl+Alt+H) on the desktop", ja: "  休眠と高速スタートアップ -> オン、電源ボタン -> 休眠、デスクトップに Hibernate.lnk ショートカット (Ctrl+Alt+H)", pt: "  hibernação e inicialização rápida -> ligado, botão de energia -> hibernar, atalho Hibernate.lnk (Ctrl+Alt+H) na área de trabalho", zh: "  休眠和快速启动 -> 开，电源按钮 -> 休眠，桌面上 Hibernate.lnk 快捷方式（Ctrl+Alt+H）", es: "  hibernación e inicio rápido -> activado, botón de encendido -> hibernar, acceso directo Hibernate.lnk (Ctrl+Alt+H) en el escritorio", de: "  Ruhezustand und Schnellstart -> an, Netzschalter -> Ruhezustand, Hibernate.lnk-Verknüpfung (Strg+Alt+H) auf dem Desktop", fr: "  veille prolongée et démarrage rapide -> activés, bouton d'alimentation -> mise en veille prolongée, raccourci Hibernate.lnk (Ctrl+Alt+H) sur le bureau", tr: "  hazırda bekleme ve hızlı başlangıç -> açık, güç düğmesi -> hazırda bekleme, masaüstünde Hibernate.lnk kısayolu (Ctrl+Alt+H)", tw: "  休眠與快速啟動 -> 開，電源按鈕 -> 休眠，桌面上的 Hibernate.lnk 捷徑 (Ctrl+Alt+H)", uk: "  сплячий режим і швидкий запуск -> увімк, кнопка живлення -> сплячий режим, ярлик Hibernate.lnk (Ctrl+Alt+H) на робочому столі"));
        }
        Group::Watermark => {
            for t in WATERMARK_TASKS {
                println!("{}", tf!("  задача  {0}   -> disabled", "  task    {0}   -> disabled", ja: "  タスク  {0}   -> disabled", pt: "  tarefa  {0}   -> disabled", zh: "  任务    {0}   -> disabled", es: "  tarea   {0}   -> deshabilitada", de: "  Aufgabe    {0}   -> disabled", fr: "  tâche    {0}   -> désactivée", tr: "  görev   {0}   -> kapalı", tw: "  工作    {0}   -> disabled", uk: "  завдання  {0}   -> вимкнено", t));
            }
        }
        _ => {}
    }
}

struct Log(File);

impl Log {
    fn line(&mut self, s: &str) -> Result<(), String> {
        writeln!(self.0, "{s}").and_then(|_| self.0.flush()).map_err(|e| e.to_string())
    }
}

/// The left-margin marker of an apply line: six columns in every language, so the text after it starts in the same column.
fn done(ok: bool) -> &'static str {
    if ok {
        t!("готово", "done  ", ja: "完了  ", pt: "pronto", zh: "完成  ", es: "listo", de: "fertig  ", fr: "terminé  ", tr: "tamamlandı  ", tw: "完成  ", uk: "готово  ")
    } else {
        t!("ОШИБКА", "FAILED", ja: "失敗  ", pt: "FALHOU", zh: "失败  ", es: "FALLÓ", de: "FEHLER", fr: "ÉCHEC", tr: "BAŞARISIZ", tw: "失敗", uk: "ПОМИЛКА")
    }
}

fn apply_services(list: &[(&str, &str)], log: &mut Log) -> Result<u32, String> {
    let mut failed = 0;
    for (svc, _) in list {
        match start_mode(svc) {
            None => println!("{}", tf!("пропуск {0}: не найдена", "skip   {0}: not present", ja: "スキップ {0}: 見つかりません", pt: "ignorar {0}: não existe", zh: "跳过   {0}：不存在", es: "omite  {0}: no existe", de: "überspr. {0}: nicht vorhanden", fr: "ignoré   {0} : absent", tr: "atla   {0}: mevcut değil", tw: "略過   {0}：不存在", uk: "пропуск {0}: не знайдено", svc)),
            Some("disabled") => println!("{}", tf!("пропуск {0}: уже отключена", "skip   {0}: already disabled", ja: "スキップ {0}: すでに無効です", pt: "ignorar {0}: já está desativado", zh: "跳过   {0}：已禁用", es: "omite  {0}: ya deshabilitado", de: "überspr. {0}: bereits deaktiviert", fr: "ignoré   {0} : déjà désactivé", tr: "atla   {0}: zaten kapalı", tw: "略過   {0}：已停用", uk: "пропуск {0}: уже вимкнено", svc)),
            Some(mode) => {
                log.line(&format!("svc|{svc}|{mode}"))?; // log BEFORE changing
                let ok = winrust_common::svc::set_start(svc, "disabled");
                winrust_common::svc::stop(svc);
                failed += !ok as u32;
                println!("{}", tf!("{0}  {1}: {2} -> disabled", "{0}  {1}: {2} -> disabled", ja: "{0}  {1}: {2} -> disabled", pt: "{0}  {1}: {2} -> disabled", zh: "{0}  {1}: {2} -> disabled", es: "{0}  {1}: {2} -> deshabilitado", fr: "{0}  {1} : {2} -> désactivé", tr: "{0}  {1}: {2} -> kapalı", tw: "{0}  {1}：{2} -> disabled", uk: "{0}  {1}: {2} -> вимкнено", done(ok), svc, mode));
            }
        }
    }
    Ok(failed)
}

fn apply_regs(list: &[(&str, &str, u32, &str)], log: &mut Log) -> Result<u32, String> {
    let mut failed = 0;
    for (key, value, data, _) in list {
        let old = match reg_val(key, value) {
            Val::Dword(d) if d == *data => {
                println!("{}", tf!("пропуск {value}: уже {data}", "skip   {value}: already {data}", ja: "スキップ {value}: すでに {data}", pt: "ignorar {value}: já é {data}", zh: "跳过   {value}：已经是 {data}", es: "omite  {value}: ya es {data}", de: "überspr. {value}: bereits {data}", fr: "ignoré   {value} : déjà {data}", tr: "atla   {value}: zaten {data}", tw: "略過   {value}：已經是 {data}", uk: "пропуск {value}: уже {data}"));
                continue;
            }
            Val::Other => {
                println!("{}", tf!("пропуск {value}: не DWORD, не трогаем", "skip   {value}: not a DWORD, left alone", ja: "スキップ {value}: DWORD ではないため変更しません", pt: "ignorar {value}: não é DWORD, mantido", zh: "跳过   {value}：不是 DWORD，保持不变", es: "omite  {value}: no es un DWORD, se deja como está", de: "überspr. {value}: kein DWORD, bleibt unverändert", fr: "ignoré   {value} : n’est pas un DWORD, laissé inchangé", tr: "atla   {value}: DWORD değil, dokunulmadı", tw: "略過   {value}：非 DWORD 類型，保持不變", uk: "пропуск {value}: не DWORD, не чіпаємо"));
                continue;
            }
            Val::Dword(d) => d.to_string(),
            Val::Missing => "-".into(),
        };
        log.line(&format!("reg|{key}|{value}|{old}"))?;
        let ok = reg_set(key, value, *data);
        failed += !ok as u32;
        println!("{}", tf!("{0}  {value} = {data}", "{0}  {value} = {data}", ja: "{0}  {value} = {data}", pt: "{0}  {value} = {data}", zh: "{0}  {value} = {data}", tw: "{0}  {value} = {data}", uk: "{0}  {value} = {data}", done(ok)));
    }
    Ok(failed)
}

fn can_replace_updaters(winget_present: bool) -> Result<(), String> {
    if winget_present {
        Ok(())
    } else {
        Err(tf!("пропуск {WINGET_TASK}: winget не установлен (App Installer из Store); службы обновления не изменены", "skip   {WINGET_TASK}: winget is not installed (App Installer from the Store); updaters left enabled", ja: "スキップ {WINGET_TASK}: winget がインストールされていません (Store のアプリ インストーラー)。更新サービスは変更されませんでした", pt: "ignorar {WINGET_TASK}: o winget não está instalado (Instalador de Aplicativos da Store); atualizadores mantidos ativos", zh: "跳过   {WINGET_TASK}：未安装 winget（商店里的应用安装程序）；更新服务保持启用", es: "omite  {WINGET_TASK}: winget no está instalado (Instalador de aplicación de la Store); actualizadores sin cambios", de: "überspr. {WINGET_TASK}: winget ist nicht installiert (App-Installer aus dem Store); Updater unverändert", fr: "ignoré   {WINGET_TASK} : winget n’est pas installé (Installeur d’applications du Store) ; services de mise à jour conservés", tr: "atla   {WINGET_TASK}: winget yüklü değil (Store'daki App Installer gerekir); güncelleyiciler değiştirilmedi", tw: "略過   {WINGET_TASK}：未安裝 winget（Microsoft Store 的應用程式安裝程式）；更新服務維持啟用", uk: "пропуск {WINGET_TASK}: winget не встановлено (App Installer із Store); служби оновлення залишено увімкненими"))
    }
}

fn apply_updaters(log: &mut Log) -> Result<u32, String> {
    can_replace_updaters(has_winget())?;
    let mut failed = apply_services(&upd_services(), log)?;
    for t in updater_tasks() {
        if task_enabled(&t) != Some(true) {
            println!("{}", tf!("пропуск {t}: уже отключена", "skip   {t}: already disabled", ja: "スキップ {t}: すでに無効です", pt: "ignorar {t}: já está desativada", zh: "跳过   {t}：已禁用", es: "omite  {t}: ya deshabilitada", de: "überspr. {t}: bereits deaktiviert", fr: "ignoré   {t} : déjà désactivée", tr: "atla   {t}: zaten kapalı", tw: "略過   {t}：已停用", uk: "пропуск {t}: уже вимкнено"));
            continue;
        }
        log.line(&format!("task|{t}"))?;
        let ok = run("schtasks.exe", &["/change", "/tn", &t, "/disable"]).0;
        failed += !ok as u32;
        println!("{}", tf!("{0}  {t}: отключена", "{0}  {t}: disabled", ja: "{0}  {t}: 無効にしました", pt: "{0}  {t}: desativada", zh: "{0}  {t}：已禁用", es: "{0}  {t}: deshabilitada", de: "{0}  {t}: deaktiviert", fr: "{0}  {t} : désactivée", tr: "{0}  {t}: kapatıldı", tw: "{0}  {t}：已停用", uk: "{0}  {t}: вимкнено", done(ok)));
    }
    if task_enabled(WINGET_TASK).is_some() {
        println!("{}", tf!("пропуск {WINGET_TASK}: уже есть", "skip   {WINGET_TASK}: already there", ja: "スキップ {WINGET_TASK}: すでにあります", pt: "ignorar {WINGET_TASK}: já existe", zh: "跳过   {WINGET_TASK}：已存在", es: "omite  {WINGET_TASK}: ya existe", de: "überspr. {WINGET_TASK}: bereits vorhanden", fr: "ignoré   {WINGET_TASK} : déjà présent", tr: "atla   {WINGET_TASK}: zaten var", tw: "略過   {WINGET_TASK}：已存在", uk: "пропуск {WINGET_TASK}: уже є"));
    } else {
        log.line(&format!("newtask|{WINGET_TASK}"))?;
        // as the signed-in user (winget is a per-user app), elevated so installers do not ask; no window (conhost --headless).
        // Nothing is looked up in folders the user can write (PATH, the WindowsApps alias, their PowerShell modules): a planted
        // winget.cmd there would run as administrator. winget.exe is taken from the installed package itself.
        let user = env::var(winrust_common::reg::SID_ENV).ok().filter(|s| winrust_common::reg::valid_sid(s)).map_or("([Security.Principal.WindowsIdentity]::GetCurrent().Name)".to_string(), |s| psq(&s));
        let system32 = format!(r"{}\System32", env::var("SystemRoot").unwrap_or_else(|_| r"C:\Windows".into()));
        let upgrade = r"$env:PSModulePath=$PSHOME+'\Modules'; $p=Get-AppxPackage Microsoft.DesktopAppInstaller | Where-Object {$_.PackageFamilyName -eq 'Microsoft.DesktopAppInstaller_8wekyb3d8bbwe'} | Select-Object -First 1; & ($p.InstallLocation+'\winget.exe') upgrade --all --silent --accept-source-agreements --accept-package-agreements --disable-interactivity";
        let conhost = psq(&format!(r"{system32}\conhost.exe"));
        let argument = psq(&format!(r#"--headless {system32}\WindowsPowerShell\v1.0\powershell.exe -NoProfile -NonInteractive -Command "{upgrade}""#));
        let dir = psq(&system32);
        let script = format!(
            "$a=New-ScheduledTaskAction -Execute {conhost} -WorkingDirectory {dir} -Argument {argument}; \
             $t=New-ScheduledTaskTrigger -Weekly -DaysOfWeek Sunday -At 12:00; \
             $s=New-ScheduledTaskSettingsSet -StartWhenAvailable -RunOnlyIfNetworkAvailable -AllowStartIfOnBatteries -ExecutionTimeLimit (New-TimeSpan -Hours 2); \
             $p=New-ScheduledTaskPrincipal -UserId {user} -LogonType Interactive -RunLevel Highest; \
             Register-ScheduledTask -TaskPath '\\WinRust\\' -TaskName 'Update apps' -Action $a -Trigger $t -Settings $s -Principal $p -Force -ErrorAction Stop | Out-Null"
        );
        let ok = ps(&script).0;
        failed += !ok as u32;
        println!("{}", tf!("{0}  {WINGET_TASK}: еженедельно winget upgrade --all (в воскресенье в 12:00 или при следующем запуске)", "{0}  {WINGET_TASK}: weekly winget upgrade --all (Sunday 12:00, or at the next start)", ja: "{0}  {WINGET_TASK}: 毎週 winget upgrade --all (日曜 12:00、または次回起動時)", pt: "{0}  {WINGET_TASK}: winget upgrade --all semanalmente (domingo às 12:00 ou na próxima inicialização)", zh: "{0}  {WINGET_TASK}：每周 winget upgrade --all（周日 12:00，或下次启动时）", es: "{0}  {WINGET_TASK}: winget upgrade --all semanal (domingo 12:00, o en el próximo inicio)", de: "{0}  {WINGET_TASK}: wöchentlich winget upgrade --all (sonntags 12:00 Uhr oder beim nächsten Start)", fr: "{0}  {WINGET_TASK} : mise à jour hebdomadaire avec winget upgrade --all (dimanche à 12 :00, ou au prochain démarrage)", tr: "{0}  {WINGET_TASK}: haftalık winget upgrade --all (Pazar 12.00 veya sonraki açılışta)", tw: "{0}  {WINGET_TASK}：每週執行 winget upgrade --all（週日 12:00，或於下次啟動時）", uk: "{0}  {WINGET_TASK}: щотижнево winget upgrade --all (щонеділі о 12:00 або під час наступного запуску)", done(ok)));
    }
    Ok(failed)
}

fn apply_defender(log: &mut Log) -> Result<u32, String> {
    let have = defender_exclusions()?;
    let paths: Vec<String> = defender_paths().into_iter().filter(|p| !have.contains(&p.to_lowercase())).collect();
    let procs: Vec<&str> = DEF_PROCS.iter().copied().filter(|p| !have.contains(&p.to_lowercase())).collect();
    if paths.is_empty() && procs.is_empty() {
        println!("{}", t!("пропуск новых исключений нет", "skip   nothing new to exclude", ja: "スキップ 新しく除外するものはありません", pt: "ignorar nada novo para excluir", zh: "跳过   没有新的排除项", es: "omite  nada nuevo que excluir", de: "überspr. keine neuen Ausschlüsse", fr: "ignoré   rien de nouveau à exclure", tr: "atla   yeni istisna yok", tw: "略過   沒有新的排除項目", uk: "пропуск: нових винятків немає"));
        return Ok(0);
    }
    for p in &paths {
        log.line(&format!("mpx|path|{p}"))?;
    }
    for p in &procs {
        log.line(&format!("mpx|proc|{p}"))?;
    }
    let list = |v: &[&str]| v.iter().map(|s| psq(s)).collect::<Vec<_>>().join(",");
    let mut cmd = "Add-MpPreference -ErrorAction Stop".to_string();
    if !paths.is_empty() {
        cmd += &format!(" -ExclusionPath {}", list(&paths.iter().map(String::as_str).collect::<Vec<_>>()));
    }
    if !procs.is_empty() {
        cmd += &format!(" -ExclusionProcess {}", list(&procs));
    }
    let ok = ps(&cmd).0;
    for p in paths.iter().map(String::as_str).chain(procs.iter().copied()) {
        println!("{}", tf!("{0}  исключить {1}", "{0}  exclude {1}", ja: "{0}  除外 {1}", pt: "{0}  excluir {1}", zh: "{0}  排除 {1}", es: "{0}  excluir {1}", de: "{0}  Ausschluss {1}", fr: "{0}  exclusion {1}", tr: "{0}  istisna {1}", tw: "{0}  排除 {1}", uk: "{0}  виключити {1}", done(ok), p));
    }
    Ok(!ok as u32)
}

fn apply_dns(log: &mut Log) -> Result<u32, String> {
    let path = hosts_path();
    let text = match read_hosts(&path) {
        Ok(text) => text,
        Err(e) if e.kind() == io::ErrorKind::NotFound => String::new(),
        Err(e) => return Err(format!("{}: {e}", path.display())), // unreadable is not empty: writing would wipe it
    };
    if text.contains(HOSTS_BEGIN) {
        println!("{}", t!("пропуск hosts: блок уже на месте", "skip   hosts: the block is already there", ja: "スキップ hosts: ブロックはすでにあります", pt: "ignorar hosts: o bloco já está lá", zh: "跳过   hosts：该区块已存在", es: "omite  hosts: el bloque ya está", de: "überspr. hosts: Der Block ist bereits vorhanden", fr: "ignoré   hosts : le blocage est déjà en place", tr: "atla   hosts: engelleme zaten var", tw: "略過   hosts：封鎖區塊已存在", uk: "пропуск hosts: блок уже на місці"));
        return Ok(0);
    }
    log.line("hosts|block")?;
    let new = format!("{}\r\n\r\n{}", text.trim_end_matches(['\r', '\n']), hosts_block());
    let ok = write_hosts(&path, new.trim_start_matches(['\r', '\n'])).is_ok();
    let _ = run("ipconfig.exe", &["/flushdns"]);
    println!("{}", tf!("{0}  hosts: заблокировано доменов: {1}", "{0}  hosts: {1} domains blocked", ja: "{0}  hosts: {1} 個のドメインをブロックしました", pt: "{0}  hosts: {1} domínios bloqueados", zh: "{0}  hosts：已拦截 {1} 个域名", es: "{0}  hosts: {1} dominios bloqueados", de: "{0}  hosts: {1} Domains blockiert", fr: "{0}  hosts : {1} domaines bloqués", tr: "{0}  hosts: {1} alan adı engellendi", tw: "{0}  hosts：已封鎖 {1} 個網域", uk: "{0}  hosts: заблоковано доменів: {1}", done(ok), BLOCK.len()));
    Ok(!ok as u32)
}

/// The Edge update updaters: their services are in `kill_services`, but their processes and folder
/// are cleared here. The browser itself (msedge.exe) is never killed — only the updater exes.
fn edge_update_exes() -> [&'static str; 5] {
    ["MicrosoftEdgeUpdate.exe", "MicrosoftEdgeUpdateBroker.exe", "MicrosoftEdgeUpdateComRegisterShell64.exe", "MicrosoftEdgeUpdateCore.exe", "MicrosoftEdgeUpdateOnDemand.exe"]
}

fn edge_update_dir() -> PathBuf {
    let x86 = env::var("ProgramFiles(x86)").unwrap_or_else(|_| r"C:\Program Files (x86)".into());
    PathBuf::from(x86).join(r"Microsoft\EdgeUpdate")
}

/// On: the services (with their old modes saved by `apply_services`), the updater processes, the
/// updater folder. Off: the services only — the folder stays gone (Edge recreates it when it
/// needs an update), which the toggle's description says up front.
fn apply_svckill(log: &mut Log) -> Result<u32, String> {
    let failed = apply_services(&kill_services(), log)?;
    let mut killed = 0;
    for exe in edge_update_exes() {
        if run("taskkill.exe", &["/f", "/im", exe]).0 {
            killed += 1;
        }
    }
    if killed == 0 {
        println!("{}", t!("       ни одного процесса обновлятора Edge не было запущено", "       no Edge updater process was running", ja: "       実行中の Edge アップデーターのプロセスはありませんでした", pt: "       nenhum processo do atualizador do Edge estava em execução", zh: "       没有 Edge 更新程序进程在运行", es: "       ningún proceso del actualizador de Edge estaba en ejecución", de: "       kein Edge-Updater-Prozess lief", fr: "       aucun processus de mise à jour d'Edge ne tournait", tr: "       çalışan bir Edge güncelleyici işlemi yoktu", tw: "       沒有 Edge 更新程式處理程序在執行", uk: "       жодного процесу оновлювача Edge не було запущено"));
    }
    if killed > 0 {
        println!("{}", tf!("{0}  остановлено процессов обновлятора Edge: {1}", "{0}  Edge updater processes stopped: {1}", ja: "{0}  停止した Edge アップデーターのプロセス: {1}", pt: "{0}  processos do atualizador do Edge parados: {1}", zh: "{0}  已停止 Edge 更新程序进程：{1}", es: "{0}  procesos del actualizador de Edge detenidos: {1}", de: "{0}  beendete Edge-Updater-Prozesse: {1}", fr: "{0}  processus de mise à jour d'Edge arrêtés : {1}", tr: "{0}  durdurulan Edge güncelleyici işlemleri: {1}", tw: "{0}  已停止 Edge 更新程式處理程序：{1}", uk: "{0}  зупинено процесів оновлювача Edge: {1}", done(true), killed));
    }
    let dir = edge_update_dir();
    if dir.is_dir() {
        let ok = fs::remove_dir_all(&dir).is_ok() && !dir.exists();
        println!("{}", tf!("{0}  папка {1} удалена (не восстанавливается: Edge пересоздаст её сама)", "{0}  the {1} folder is deleted (not restored: Edge recreates it itself)", ja: "{0}  フォルダー {1} を削除 (復元しません: Edge が自分で再作成します)", pt: "{0}  a pasta {1} foi apagada (não é restaurada: o Edge a recria sozinho)", zh: "{0}  已删除文件夹 {1}（不还原：Edge 会自行重建）", es: "{0}  la carpeta {1} se ha borrado (no se restaura: Edge la vuelve a crear solo)", de: "{0}  der Ordner {1} ist gelöscht (wird nicht wiederhergestellt: Edge erstellt ihn selbst neu)", fr: "{0}  le dossier {1} est supprimé (non restauré : Edge le recrée lui-même)", tr: "{0}  {1} klasörü silindi (geri yüklenmez: Edge kendisi yeniden oluşturur)", tw: "{0}  已刪除資料夾 {1}（不還原：Edge 會自行重建）", uk: "{0}  теку {1} видалено (не відновлюється: Edge створить її сам)", done(ok), dir.display()));
        if !ok {
            println!("{}", tf!("       некоторые файлы заняты и остались", "       some files were in use and stay", ja: "       使用中のファイルがいくつか残りました", pt: "       alguns arquivos estavam em uso e ficaram", zh: "       部分文件被占用而保留", es: "       algunos archivos estaban en uso y se quedaron", de: "       einige Dateien waren in Verwendung und blieben", fr: "       certains fichiers étaient utilisés et restent", tr: "       bazı dosyalar kullanımda olduğundan kaldı", tw: "       部分檔案使用中而保留", uk: "       деякі файли були зайняті й лишилися"));
        }
    }
    Ok(failed)
}

/// Current power-button values: the query prints two stable hex indices (AC first, then DC) after
/// localized labels; only 0-3 are legal button actions.
fn power_button_values() -> Option<(u32, u32)> {
    let (_, out) = run("powercfg.exe", &["/q", "SCHEME_CURRENT", "SUB_BUTTONS", "PBUTTONACTION"]);
    let hexes: Vec<u32> = out.split("0x").skip(1).filter_map(|s| u32::from_str_radix(s.trim_start_matches(['0', 'x']).chars().take(8).collect::<String>().as_str(), 16).ok()).collect();
    match hexes.as_slice() {
        [ac, dc] if *ac <= 3 && *dc <= 3 => Some((*ac, *dc)),
        _ => None,
    }
}

const HIBERNATE_SHORTCUT: &str = "Hibernate.lnk";

/// The shortcut lives on the desktop; undo only accepts our own file name in a Desktop folder.
fn shortcut_undo_ok(path: &str) -> bool {
    let p = Path::new(path);
    p.file_name().is_some_and(|n| n == HIBERNATE_SHORTCUT)
        && p.parent().and_then(|d| d.file_name()).is_some_and(|d| d == "Desktop")
}

/// On: hibernation itself, fast startup, the power button hibernates, a Ctrl+Alt+H desktop
/// shortcut. Everything but the shortcut has its old value saved first.
fn apply_hibernate(log: &mut Log) -> Result<u32, String> {
    let mut failed = 0;
    // HibernateEnabled holds the switch: 0 is off. A missing value means the switch was never
    // touched (hibernation is on by default), so there is nothing to flip and nothing to remember.
    if reg::get_dword(POWER_KEY, "HibernateEnabled") == Some(0) {
        log.line("hib|off")?; // undo flips it back with powercfg, which also clears hiberfil.sys
        let ok = run("powercfg.exe", &["/hibernate", "on"]).0;
        failed += !ok as u32;
        println!("{}", tf!("{0}  спящий режим включён", "{0}  hibernation is on", ja: "{0}  休眠を有効にしました", pt: "{0}  hibernação ativada", zh: "{0}  已开启休眠", es: "{0}  hibernación activada", de: "{0}  Ruhezustand ist an", fr: "{0}  mise en veille prolongée activée", tr: "{0}  hazırda bekleme açık", tw: "{0}  已開啟休眠", uk: "{0}  сплячий режим увімкнено", done(ok)));
    } else {
        println!("{}", tf!("пропуск спящий режим уже включён", "skip   hibernation is already on", ja: "スキップ 休眠はすでに有効です", pt: "ignorar  a hibernação já está ativada", zh: "跳过   休眠已开启", es: "omite  la hibernación ya está activada", de: "überspr. Ruhezustand ist bereits an", fr: "ignoré   la mise en veille prolongée est déjà activée", tr: "atla   hazırda bekleme zaten açık", tw: "略過   休眠已開啟", uk: "пропуск сплячий режим уже увімкнено"));
    }
    if reg::get_dword(POWER_KEY, "HiberbootEnabled") != Some(1) {
        failed += apply_regs(&hibernate_regs(), log)?;
    } else {
        println!("{}", tf!("пропуск быстрый запуск уже включён", "skip   fast startup is already on", ja: "スキップ 高速スタートアップはすでに有効です", pt: "ignorar  a inicialização rápida já está ativada", zh: "跳过   快速启动已开启", es: "omite  el inicio rápido ya está activado", de: "überspr. Schnellstart ist bereits an", fr: "ignoré   le démarrage rapide est déjà activé", tr: "atla   hızlı başlangıç zaten açık", tw: "略過   快速啟動已開啟", uk: "пропуск швидкий запуск уже увімкнено"));
    }
    let (ac, dc) = match power_button_values() {
        Some(v) => v,
        None => {
            println!("{}", t!("пропуск кнопка питания: текущее значение не прочитано, кнопку не трогаем", "skip   power button: the current value could not be read, the button is left alone", ja: "スキップ 電源ボタン: 現在の値を読めなかったため変更しません", pt: "ignorar botão de energia: o valor atual não pôde ser lido, o botão fica como está", zh: "跳过   电源按钮：未能读取当前值，不改动按钮", es: "omite  botón de energía: no se pudo leer el valor actual, el botón queda como está", de: "überspr. Netzschalter: der aktuelle Wert konnte nicht gelesen werden, unverändert", fr: "ignoré   bouton d'alimentation : la valeur actuelle n'a pas pu être lue, le bouton reste tel quel", tr: "atla   güç düğmesi: geçerli değer okunamadı, düğmeye dokunulmadı", tw: "略過   電源按鈕：無法讀取目前值，不作變更", uk: "пропуск кнопка живлення: поточне значення не прочитано, кнопку не чіпаємо"));
            (2, 2)
        }
    };
    if ac != 2 {
        log.line(&format!("pwr|ac|{ac}"))?;
        failed += !run("powercfg.exe", &["/setacvalueindex", "SCHEME_CURRENT", "SUB_BUTTONS", "PBUTTONACTION", "2"]).0 as u32;
        println!("{}", tf!("{0}  кнопка питания (от сети) -> спящий режим", "{0}  power button (on AC) -> hibernate", ja: "{0}  電源ボタン (AC) -> 休眠", pt: "{0}  botão de energia (na tomada) -> hibernar", zh: "{0}  电源按钮（接通电源）-> 休眠", es: "{0}  botón de encendido (con corriente) -> hibernar", de: "{0}  Netzschalter (am Netz) -> Ruhezustand", fr: "{0}  bouton d'alimentation (sur secteur) -> mise en veille prolongée", tr: "{0}  güç düğmesi (fişte) -> hazırda bekleme", tw: "{0}  電源按鈕 (接電) -> 休眠", uk: "{0}  кнопка живлення (від мережі) -> сплячий режим", done(true)));
    }
    if dc != 2 {
        log.line(&format!("pwr|dc|{dc}"))?;
        failed += !run("powercfg.exe", &["/setdcvalueindex", "SCHEME_CURRENT", "SUB_BUTTONS", "PBUTTONACTION", "2"]).0 as u32;
        println!("{}", tf!("{0}  кнопка питания (от батареи) -> спящий режим", "{0}  power button (on battery) -> hibernate", ja: "{0}  電源ボタン (電池) -> 休眠", pt: "{0}  botão de energia (na bateria) -> hibernar", zh: "{0}  电源按钮（电池）-> 休眠", es: "{0}  botón de encendido (con batería) -> hibernar", de: "{0}  Netzschalter (Akku) -> Ruhezustand", fr: "{0}  bouton d'alimentation (sur batterie) -> mise en veille prolongée", tr: "{0}  güç düğmesi (pilde) -> hazırda bekleme", tw: "{0}  電源按鈕 (電池) -> 休眠", uk: "{0}  кнопка живлення (від батареї) -> сплячий режим", done(true)));
    }
    if ac != 2 || dc != 2 {
        let _ = run("powercfg.exe", &["/setactive", "SCHEME_CURRENT"]);
    }
    let Some(home) = env::var_os("USERPROFILE").map(PathBuf::from) else { return Ok(failed) };
    let lnk = home.join("Desktop").join(HIBERNATE_SHORTCUT);
    if lnk.is_file() {
        println!("{}", tf!("пропуск ярлык {} уже есть", "skip   the {} shortcut is already there", ja: "スキップ ショートカット {} はすでにあります", pt: "ignorar o atalho {} já existe", zh: "跳过   快捷方式 {} 已存在", es: "omite  el acceso directo {} ya existe", de: "überspr. die Verknüpfung {} gibt es schon", fr: "ignoré   le raccourci {} existe déjà", tr: "atla   {} kısayolu zaten var", tw: "略過   捷徑 {} 已存在", uk: "пропуск ярлик {} уже є", HIBERNATE_SHORTCUT));
        return Ok(failed);
    }
    let win = env::var("SystemRoot").unwrap_or_else(|_| r"C:\Windows".into());
    let script = format!(
        "$d=[Environment]::GetFolderPath('Desktop'); $s=New-Object -ComObject WScript.Shell -ErrorAction Stop; \
         $l=$s.CreateShortcut((Join-Path $d '{}')); $l.TargetPath='{}\\System32\\shutdown.exe'; $l.Arguments='/h'; $l.Hotkey='Ctrl+Alt+H'; $l.Save(); (Join-Path $d '{}')",
        HIBERNATE_SHORTCUT, win, HIBERNATE_SHORTCUT
    );
    let (ok, out) = ps(&script);
    // the path PowerShell actually created the shortcut at (the Desktop can be redirected to OneDrive)
    let created_path = out.lines().last().map(|l| l.trim().to_string()).filter(|l| !l.is_empty() && shortcut_undo_ok(l));
    let created = ok && created_path.is_some();
    if let Some(p) = &created_path {
        log.line(&format!("shortcut|{p}"))?;
    }
    failed += !created as u32;
    println!("{}", tf!("{0}  ярлык «Спящий режим» на рабочем столе, Ctrl+Alt+H", "{0}  a 'Hibernate' shortcut on the desktop, Ctrl+Alt+H", ja: "{0}  デスクトップに「休眠」ショートカット、Ctrl+Alt+H", pt: "{0}  um atalho 'Hibernar' na área de trabalho, Ctrl+Alt+H", zh: "{0}  桌面上的“休眠”快捷方式，Ctrl+Alt+H", es: "{0}  un acceso directo 'Hibernar' en el escritorio, Ctrl+Alt+H", de: "{0}  eine „Ruhezustand“-Verknüpfung auf dem Desktop, Strg+Alt+H", fr: "{0}  un raccourci « Veille prolongée » sur le bureau, Ctrl+Alt+H", tr: "{0}  masaüstünde 'Hazırda Beklet' kısayolu, Ctrl+Alt+H", tw: "{0}  桌面上的「休眠」捷徑，Ctrl+Alt+H", uk: "{0}  ярлик «Сплячий режим» на робочому столі, Ctrl+Alt+H", done(created)));
    Ok(failed)
}

/// On: the paint/notification policies, the two licensing services, their four restart tasks.
/// No shell restart on purpose — the text disappears after the next sign-out.
fn apply_watermark(log: &mut Log) -> Result<u32, String> {
    let mut failed = apply_regs(&watermark_regs(), log)? + apply_services(&watermark_services(), log)?;
    for t in WATERMARK_TASKS {
        if task_enabled(t) != Some(true) {
            println!("{}", tf!("пропуск {t}: уже отключена", "skip   {t}: already disabled", ja: "スキップ {t}: すでに無効です", pt: "ignorar {t}: já está desativada", zh: "跳过   {t}：已禁用", es: "omite  {t}: ya deshabilitada", de: "überspr. {t}: bereits deaktiviert", fr: "ignoré   {t} : déjà désactivée", tr: "atla   {t}: zaten kapalı", tw: "略過   {t}：已停用", uk: "пропуск {t}: уже вимкнено"));
            continue;
        }
        log.line(&format!("task|{t}"))?;
        let ok = run("schtasks.exe", &["/change", "/tn", t, "/disable"]).0;
        failed += !ok as u32;
        println!("{}", tf!("{0}  {t}: отключена", "{0}  {t}: disabled", ja: "{0}  {t}: 無効にしました", pt: "{0}  {t}: desativada", zh: "{0}  {t}：已禁用", es: "{0}  {t}: deshabilitada", de: "{0}  {t}: deaktiviert", fr: "{0}  {t} : désactivée", tr: "{0}  {t}: kapatıldı", tw: "{0}  {t}：已停用", uk: "{0}  {t}: вимкнено", done(ok)));
    }
    println!("{}", t!("надпись исчезнет после следующего выхода из системы или перезагрузки (оболочку не перезапускаем)", "the text disappears after the next sign-out or reboot (the shell is not restarted)", ja: "文字は次のサインアウトまたは再起動後に消えます (シェルは再起動しません)", pt: "o texto desaparece após a próxima saída ou reinicialização (o shell não é reiniciado)", zh: "字样会在下次注销或重启后消失（不重启外壳）", es: "el texto desaparece tras el próximo cierre de sesión o reinicio (no se reinicia el shell)", de: "der Text verschwindet nach der nächsten Abmeldung oder einem Neustart (die Shell wird nicht neu gestartet)", fr: "le texte disparaît après la prochaine déconnexion ou un redémarrage (le shell n'est pas redémarré)", tr: "yazı bir sonraki oturum kapatmada veya yeniden başlatmada kaybolur (kabuk yeniden başlatılmaz)", tw: "字樣會在下次登出或重新開機後消失（不重新啟動殼層）", uk: "напис зникне після наступного виходу з системи або перезавантаження (оболонку не перезапускаємо)"));
    Ok(failed)
}

fn apply(g: Group) -> Result<(), String> {
    let path = undo_path(g);
    let dir = path.parent().unwrap();
    // a junction put there by another user must not be followed (and re-permissioned below)
    if fs::symlink_metadata(dir).is_ok_and(|m| m.file_type().is_symlink()) {
        let _ = fs::remove_dir(dir);
    }
    fs::create_dir_all(dir).map_err(|e| tf!("не удалось создать {}: {e} (запустите от администратора)", "cannot create {}: {e} (run as admin)", ja: "{} を作成できません: {e} (管理者として実行してください)", pt: "não foi possível criar {}: {e} (execute como administrador)", zh: "无法创建 {}：{e}（请以管理员身份运行）", es: "no se puede crear {}: {e} (ejecuta como administrador)", de: "{} kann nicht erstellt werden: {e} (als Administrator ausführen)", fr: "impossible de créer {} : {e} (exécutez en tant qu’administrateur)", tr: "{} oluşturulamadı: {e} (yönetici olarak aç)", tw: "無法建立 {}：{e}（請以系統管理員身分執行）", uk: "не вдалося створити {}: {e} (запустіть від адміністратора)", dir.display()))?;
    // only administrators may write here: the undo files are replayed elevated
    let d = dir.display().to_string();
    let _ = run("icacls.exe", &[&d, "/setowner", "*S-1-5-32-544", "/Q"]);
    let _ = run("icacls.exe", &[&d, "/inheritance:r", "/grant:r", "*S-1-5-32-544:(OI)(CI)F", "*S-1-5-18:(OI)(CI)F", "*S-1-5-32-545:(OI)(CI)RX", "/Q"]);
    let f = OpenOptions::new().create(true).append(true).open(&path).map_err(|e| tf!("{}: {e}", "{}: {e}", ja: "{}: {e}", pt: "{}: {e}", zh: "{}: {e}", fr: "{} : {e}", tw: "{}：{e}", uk: "{}: {e}", path.display()))?;
    let mut log = Log(f);
    let result = (|| Ok::<u32, String>(match g {
        Group::Base => apply_services(&services(), &mut log)? + apply_regs(&regs(), &mut log)?,
        Group::Updaters => apply_updaters(&mut log)?,
        Group::Defender => apply_defender(&mut log)?,
        Group::Ntfs => apply_regs(&ntfs_regs(), &mut log)?,
        Group::Dns => apply_dns(&mut log)?,
        Group::Background => apply_regs(&bg_regs(), &mut log)?,
        Group::Vbs => apply_regs(&vbs_regs(), &mut log)?,
        Group::SvcKill => apply_svckill(&mut log)?,
        Group::Hibernate => apply_hibernate(&mut log)?,
        Group::Watermark => apply_watermark(&mut log)?,
    }))();
    drop(log);
    // nothing was changed (all skipped, or an error before the first change): no undo file, so the group does not show as applied
    if fs::metadata(&path).is_ok_and(|m| m.len() == 0) {
        let _ = fs::remove_file(&path);
    }
    let failed = result?;
    println!("{}", tf!("\nИнформация для отмены сохранена в {}. Некоторые изменения вступят в силу после перезагрузки или выхода из учётной записи.", "\nUndo information saved to {}. Some changes need a reboot or sign-out.", ja: "\n元に戻す情報を {} に保存しました。一部の変更は再起動またはサインアウト後に有効になります。", pt: "\nInformações de desfazer salvas em {}. Algumas alterações exigem reiniciar ou sair da conta.", zh: "\n撤销信息已保存到 {}。部分更改需要重启或注销后生效。", es: "\nInformación para deshacer guardada en {}. Algunos cambios necesitan reiniciar o cerrar sesión.", de: "\nRückgängig-Informationen in {} gespeichert. Einige Änderungen erfordern einen Neustart oder eine Abmeldung.", fr: "\nInformations d’annulation enregistrées dans {}. Certaines modifications nécessitent un redémarrage ou une déconnexion.", tr: "\nGeri alma bilgisi {} konumuna kaydedildi. Bazı değişiklikler için yeniden başlatma veya oturumu kapatma gerekir.", tw: "\n還原資訊已儲存至 {}。部分變更需要重新啟動或登出後生效。", uk: "\nДані для скасування збережено у {}. Деякі зміни набудуть чинності після перезавантаження або виходу з облікового запису.", path.display()));
    if failed > 0 { Err(tf!("не удалось применить изменения: {failed} (запустите от администратора)", "{failed} change(s) failed (run as administrator)", ja: "{failed} 件の変更に失敗しました (管理者として実行してください)", pt: "falha em {failed} alteração(ões) (execute como administrador)", zh: "{failed} 项更改失败（请以管理员身份运行）", es: "fallaron {failed} cambio(s) (ejecuta como administrador)", de: "{failed} Änderung(en) fehlgeschlagen (als Administrator ausführen)", fr: "{failed} modification(s) échouée(s) (exécutez en tant qu’administrateur)", tr: "{failed} değişiklik başarısız (yönetici olarak aç)", tw: "{failed} 項變更失敗（請以系統管理員身分執行）", uk: "не вдалося застосувати зміни: {failed} (запустіть від імені адміністратора)")) } else { Ok(()) }
}

/// The left-margin marker of an undo line: eight columns in every language.
fn restored(ok: bool) -> &'static str {
    if ok {
        t!("восстановлено", "restored", ja: "復元    ", pt: "restaurado", zh: "已恢复  ", es: "restaurado", de: "wiederhergestellt", fr: "restauré", tr: "geri yüklendi", tw: "已還原", uk: "відновлено")
    } else {
        t!("ОШИБКА  ", "FAILED  ", ja: "失敗    ", pt: "FALHOU   ", zh: "失败    ", es: "FALLÓ", de: "FEHLER  ", fr: "ÉCHEC  ", tr: "BAŞARISIZ  ", tw: "失敗    ", uk: "ПОМИЛКА  ")
    }
}

enum UndoEntry<'a> {
    Service { name: &'a str, mode: &'a str },
    Registry { key: &'a str, value: &'a str, previous: &'a str },
    EnableTask(&'a str),
    DeleteTask(&'a str),
    DefenderExclusion { kind: &'static str, value: &'a str },
    HostsBlock,
    HibernateOff,
    PowerButton { side: &'a str, value: u32 },
    Shortcut(&'a str),
}

fn parse_undo_line(line: &str) -> Option<UndoEntry<'_>> {
    if line.contains('\0') {
        return None;
    }
    let fields: Vec<_> = line.split('|').collect();
    let present = |field: &str| !field.trim().is_empty();
    Some(match fields.as_slice() {
        ["svc", name, mode @ ("auto" | "delayed-auto" | "demand" | "disabled")] if present(name) => {
            UndoEntry::Service { name, mode }
        }
        ["reg", key, value, previous] if present(key) && present(value)
            && (*previous == "-" || previous.parse::<u32>().is_ok()) =>
        {
            UndoEntry::Registry { key, value, previous }
        }
        ["task", name] if present(name) => UndoEntry::EnableTask(name),
        ["newtask", name] if present(name) => UndoEntry::DeleteTask(name),
        ["mpx", "path", value] if present(value) => UndoEntry::DefenderExclusion { kind: "Path", value },
        ["mpx", "proc", value] if present(value) => UndoEntry::DefenderExclusion { kind: "Process", value },
        ["hosts", "block"] => UndoEntry::HostsBlock,
        ["hib", "off"] => UndoEntry::HibernateOff,
        ["pwr", side @ ("ac" | "dc"), hex] if present(hex) => {
            // only a legal button action survives the parse: a planted line cannot set arbitrary values
            let value = u32::from_str_radix(hex.trim_start_matches("0x"), 16).ok().filter(|v| *v <= 3)?;
            UndoEntry::PowerButton { side, value }
        }
        ["shortcut", path] if shortcut_undo_ok(path) => UndoEntry::Shortcut(path),
        _ => return None,
    })
}

fn delete_saved_value(key: &str, value: &str) -> bool {
    let target = reg::user_path(key);
    if target != key {
        // A user's unloaded hive does not prove that the backed-up value is absent.
        let hive = target.splitn(3, '\\').take(2).collect::<Vec<_>>().join("\\");
        if !reg::exists(&hive, None) {
            return false;
        }
    }
    reg::delete_value(&target, value)
}

fn powershell_confirms_absence((ok, output): (bool, String)) -> bool {
    ok && output.trim() == "absent"
}

fn task_is_missing(path: &str, powershell: impl FnOnce(&str) -> (bool, String)) -> bool {
    let Some((folder, task)) = path.rsplit_once('\\') else { return false };
    if task.is_empty() {
        return false;
    }
    let folder = psq(if folder.is_empty() { r"\" } else { folder });
    let task = psq(task);
    // Ask for the exact task. Only file/path-not-found from the lookup proves absence.
    let script = format!(
        "$s=New-Object -ComObject Schedule.Service -ErrorAction Stop; $s.Connect(); \
         try {{ $null=$s.GetFolder({folder}).GetTask({task}) }} catch {{ \
             $e=$_.Exception; while ($null -ne $e) {{ \
                 if ($e.HResult -eq -2147024894 -or $e.HResult -eq -2147024893) {{ 'absent'; return }} \
                 $e=$e.InnerException \
             }}; throw \
         }}"
    );
    powershell_confirms_absence(powershell(&script))
}

fn restore_defender_exclusion(
    kind: &str,
    value: &str,
    mut powershell: impl FnMut(&str) -> (bool, String),
) -> bool {
    let value = psq(value);
    if powershell(&format!("Remove-MpPreference -ErrorAction Stop -Exclusion{kind} {value}")).0 {
        return true;
    }

    // A prior attempt can have removed it. A hidden or unverifiable list cannot prove absence.
    powershell_confirms_absence(powershell(&format!(
        "$p=Get-MpPreference -ErrorAction Stop; \
         if ($null -ne $p) {{ \
             $visibility = $p.PSObject.Properties['HideExclusionsFromLocalAdmins']; \
             if ($null -ne $visibility -and $null -ne $visibility.Value -and $visibility.Value -eq 0 \
                 -and $p.Exclusion{kind} -notcontains {value}) {{ 'absent' }} \
         }}"
    )))
}

/// An undo file sits in ProgramData, where another user could have planted one: only what debloat itself changes is put back.
fn known(entry: &UndoEntry<'_>) -> bool {
    match *entry {
        UndoEntry::Service { name, .. } => {
            services().iter().chain(&upd_services()).chain(&kill_services()).chain(&watermark_services()).any(|s| s.0.eq_ignore_ascii_case(name))
        }
        UndoEntry::Registry { key, value, .. } => {
            regs().into_iter().chain(ntfs_regs()).chain(bg_regs()).chain(vbs_regs()).chain(watermark_regs()).chain(hibernate_regs()).any(|r| r.0.eq_ignore_ascii_case(key) && r.1.eq_ignore_ascii_case(value))
        }
        UndoEntry::EnableTask(name) => UPD_TASKS.iter().chain(WATERMARK_TASKS.iter()).any(|p| name.to_lowercase().starts_with(&p.to_lowercase())),
        UndoEntry::DeleteTask(name) => name == WINGET_TASK,
        UndoEntry::DefenderExclusion { .. } | UndoEntry::HostsBlock => true,
        // validated at parse time to a legal button action and our own shortcut name
        UndoEntry::HibernateOff | UndoEntry::PowerButton { .. } | UndoEntry::Shortcut(_) => true,
    }
}

fn restore_entry(entry: UndoEntry<'_>) -> bool {
    if !known(&entry) {
        return false;
    }
    match entry {
        UndoEntry::Service { name, mode } => winrust_common::svc::set_start(name, mode),
        UndoEntry::Registry { key, value, previous: "-" } => delete_saved_value(key, value),
        UndoEntry::Registry { key, value, previous } => {
            previous.parse().is_ok_and(|data| reg_set(key, value, data))
        }
        UndoEntry::EnableTask(name) => {
            run("schtasks.exe", &["/change", "/tn", name, "/enable"]).0 || task_is_missing(name, ps)
        }
        UndoEntry::DeleteTask(name) => {
            run("schtasks.exe", &["/delete", "/tn", name, "/f"]).0 || task_is_missing(name, ps)
        }
        // Defender was removed from Windows: its cmdlets are gone too, only the registry can still hold the exclusion
        UndoEntry::DefenderExclusion { kind, value } if !winrust_common::svc::exists("WinDefend") => {
            let key = if kind == "Path" { "Paths" } else { "Processes" };
            reg::delete_value(&format!(r"HKLM\SOFTWARE\Microsoft\Windows Defender\Exclusions\{key}"), value)
        }
        UndoEntry::DefenderExclusion { kind, value } => restore_defender_exclusion(kind, value, ps),
        UndoEntry::HostsBlock => {
            let path = hosts_path();
            let ok = read_hosts(&path).is_ok_and(|text| write_hosts(&path, &strip_block(&text)).is_ok());
            let _ = run("ipconfig.exe", &["/flushdns"]);
            ok
        }
        UndoEntry::HibernateOff => run("powercfg.exe", &["/hibernate", "off"]).0,
        UndoEntry::PowerButton { side, value } => {
            let cmd = if side == "ac" { "/setacvalueindex" } else { "/setdcvalueindex" };
            let v = format!("{value}");
            let ok = run("powercfg.exe", &[cmd, "SCHEME_CURRENT", "SUB_BUTTONS", "PBUTTONACTION", &v]).0;
            let _ = run("powercfg.exe", &["/setactive", "SCHEME_CURRENT"]);
            ok
        }
        UndoEntry::Shortcut(path) => {
            let p = Path::new(path);
            p.is_file() && fs::remove_file(p).is_ok()
        }
    }
}

fn undo_journal(path: &Path, read: io::Result<String>, mut restore: impl FnMut(UndoEntry<'_>) -> bool) -> Result<(), String> {
    let text = match read {
        Ok(text) => text,
        Err(error) if error.kind() == io::ErrorKind::NotFound => {
            println!("{}", t!("отменять нечего (нет файла отмены)", "nothing to undo (no undo file)", ja: "元に戻すものはありません (元に戻すファイルがありません)", pt: "nada para desfazer (sem arquivo de desfazer)", zh: "没有可撤销的内容（没有撤销文件）", es: "nada que deshacer (no hay archivo para deshacer)", de: "nichts rückgängig zu machen (keine Rückgängig-Datei)", fr: "rien à annuler (aucun fichier d’annulation)", tr: "geri alınacak bir şey yok (geri alma dosyası yok)", tw: "沒有可還原的項目（找不到還原檔案）", uk: "скасовувати нічого (немає файлу скасування)"));
            return Ok(());
        }
        Err(error) => return Err(tf!("Не удалось прочитать файл отмены {}: {error}", "Could not read undo file {}: {error}", ja: "元に戻すファイル {} を読み取れませんでした: {error}", pt: "Não foi possível ler o arquivo de desfazer {}: {error}", zh: "无法读取撤销文件 {}：{error}", es: "No se pudo leer el archivo para deshacer {}: {error}", de: "Rückgängig-Datei {} konnte nicht gelesen werden: {error}", fr: "Impossible de lire le fichier d’annulation {} : {error}", tr: "{} geri alma dosyası okunamadı: {error}", tw: "無法讀取還原檔案 {}：{error}", uk: "Не вдалося прочитати файл скасування {}: {error}", path.display())),
    };
    let invalid = |line| tf!("Неверная строка {line} в файле отмены {}; файл сохранён", "Invalid line {line} in undo file {}; the file was kept", ja: "元に戻すファイル {} の {line} 行目が無効です。ファイルは保持されました", pt: "Linha {line} inválida no arquivo de desfazer {}; o arquivo foi mantido", zh: "撤销文件 {} 的第 {line} 行无效，文件已保留", es: "Línea {line} no válida en el archivo para deshacer {}; el archivo se conservó", de: "Ungültige Zeile {line} in der Rückgängig-Datei {}; die Datei wurde beibehalten", fr: "Ligne {line} invalide dans le fichier d’annulation {} ; le fichier a été conservé", tr: "Geri alma dosyasında geçersiz satır {line}: {}; dosya korundu", tw: "還原檔案 {} 的第 {line} 行無效；檔案已保留", uk: "Неправильний рядок {line} у файлі скасування {}; файл збережено", path.display());
    let entries: Vec<_> = text.lines().enumerate().map(|(index, line)| {
        parse_undo_line(line).map(|entry| (line, entry)).ok_or_else(|| invalid(index + 1))
    }).collect::<Result<_, _>>()?;
    // The writer terminates each record before applying its change. A torn final record can still look valid.
    if !text.is_empty() && !text.ends_with('\n') {
        return Err(invalid(entries.len()));
    }

    let mut failed = 0;
    // The first entry for each item holds the original value, so play later entries back first.
    for (line, entry) in entries.into_iter().rev() {
        let ok = restore(entry);
        failed += !ok as u32;
        println!("{}", tf!("{0}  {1}", "{0}  {1}", ja: "{0}  {1}", pt: "{0}  {1}", zh: "{0}  {1}", tw: "{0}  {1}", uk: "{0}  {1}", restored(ok), line));
    }
    if failed > 0 {
        return Err(tf!("{failed} элемент(ов) не восстановлено; файл отмены сохранён в {}", "{failed} item(s) not restored; the undo file is kept at {}", ja: "{failed} 件を元に戻せませんでした。元に戻すファイルは {} に残っています", pt: "{failed} item(ns) não restaurado(s); o arquivo de desfazer foi mantido em {}", zh: "{failed} 项未能恢复；撤销文件保留在 {}", es: "{failed} elemento(s) sin restaurar; el archivo para deshacer se conserva en {}", de: "{failed} Element(e) nicht wiederhergestellt; die Rückgängig-Datei bleibt unter {} erhalten", fr: "{failed} élément(s) non restauré(s) ; le fichier d’annulation est conservé dans {}", tr: "{failed} öğe geri yüklenemedi; geri alma dosyası burada: {}", tw: "{failed} 個項目未能還原；還原檔案已保留於 {}", uk: "{failed} ел. не відновлено; файл скасування збережено в {}", path.display()));
    }
    fs::remove_file(path).map_err(|e| e.to_string())?;
    println!("{}", t!("\nВсё восстановлено (службы снова запустятся после перезагрузки или вручную).", "\nRestored (services start again after a reboot or by hand).", ja: "\n復元しました (サービスは再起動後、または手動で再び開始されます)。", pt: "\nRestaurado (os serviços voltam a iniciar após reiniciar ou manualmente).", zh: "\n已恢复（服务会在重启后或手动启动时重新运行）。", es: "\nRestaurado (los servicios vuelven a iniciarse tras reiniciar o a mano).", de: "\nWiederhergestellt (Dienste starten nach einem Neustart oder von Hand wieder).", fr: "\nRestauré (les services redémarreront après un redémarrage ou manuellement).", tr: "\nGeri yüklendi (hizmetler yeniden başlatınca veya elle çalışır).", tw: "\n已全部還原（服務將在重新啟動或手動啟動後再次執行）。", uk: "\nУсе відновлено (служби знову запустяться після перезавантаження або вручну)."));
    Ok(())
}

fn undo(g: Group) -> Result<(), String> {
    let path = undo_path(g);
    undo_journal(&path, fs::read_to_string(&path), restore_entry)
}

fn main() {
    winrust_common::utf8_console();
    let args: Vec<String> = env::args().skip(1).collect();
    let group = match args.iter().find(|a| !a.starts_with("--")) {
        None => Group::Base,
        Some(g) => match Group::parse(g) {
            Some(g) => g,
            None => {
                eprintln!("{}", tf!("неизвестная группа '{g}' (updaters, defender, ntfs, dns, background, vbs, services, hibernate, watermark)", "unknown group '{g}' (updaters, defender, ntfs, dns, background, vbs, services, hibernate, watermark)", ja: "不明なグループ '{g}' (updaters、defender、ntfs、dns、background、vbs、services、hibernate、watermark)", pt: "grupo desconhecido '{g}' (updaters, defender, ntfs, dns, background, vbs, services, hibernate, watermark)", zh: "未知的组 '{g}'（updaters、defender、ntfs、dns、background、vbs、services、hibernate、watermark）", es: "grupo desconocido '{g}' (updaters, defender, ntfs, dns, background, vbs, services, hibernate, watermark)", de: "unbekannte Gruppe '{g}' (updaters, defender, ntfs, dns, background, vbs, services, hibernate, watermark)", fr: "groupe inconnu '{g}' (updaters, defender, ntfs, dns, background, vbs, services, hibernate, watermark)", tr: "'{g}' grubu bilinmiyor (updaters, defender, ntfs, dns, background, vbs, services, hibernate, watermark)", tw: "未知的群組 '{g}'（updaters、defender、ntfs、dns、background、vbs、services、hibernate、watermark）", uk: "невідома група '{g}' (updaters, defender, ntfs, dns, background, vbs, services, hibernate, watermark)"));
                std::process::exit(2);
            }
        },
    };
    let has = |f: &str| args.iter().any(|a| a == f);
    let r = if has("--status") {
        let on = undo_path(group).is_file();
        println!("{}", if on { t!("включено", "on", ja: "オン", pt: "ligado", zh: "开", es: "activado", de: "an", fr: "activé", tr: "açık", tw: "開啟", uk: "увімкнено") } else { t!("выключено", "off", ja: "オフ", pt: "desligado", zh: "关", es: "desactivado", de: "aus", fr: "désactivé", tr: "kapalı", tw: "關閉", uk: "вимкнено") });
        std::process::exit(!on as i32);
    } else if has("--apply") {
        apply(group)
    } else if has("--undo") {
        undo(group)
    } else {
        plan(group);
        Ok(())
    };
    if let Err(e) = r {
        eprintln!("{e}");
        std::process::exit(1);
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn undo_treats_only_a_missing_journal_as_success() {
        let path = Path::new("undo.txt");
        let absent = Err(io::ErrorKind::NotFound.into());
        assert!(undo_journal(path, absent, |_| panic!("unexpected restore")).is_ok());
        for kind in [io::ErrorKind::PermissionDenied, io::ErrorKind::InvalidData] {
            let error = Err(kind.into());
            assert!(undo_journal(path, error, |_| panic!("unexpected restore")).is_err());
        }
    }

    #[test]
    fn undo_leaves_journal_intact_until_a_retry_succeeds() {
        let dir = env::temp_dir().join(format!(
            "winrust-debloat-undo-{}-{}",
            std::process::id(),
            std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).unwrap().as_nanos(),
        ));
        fs::create_dir(&dir).unwrap();
        let path = dir.join("undo.txt");
        for invalid in [
            "svc|DiagTrack|auto\nunknown|record\nhosts|block\n",
            "svc|DiagTrack|auto\nreg|HKLM\\Example|Value|invalid\n",
            "svc|DiagTrack|auto\nreg|HKLM\\Example|Value|1",
        ] {
            fs::write(&path, invalid).unwrap();
            assert!(undo_journal(&path, fs::read_to_string(&path), |_| panic!("unexpected restore")).is_err());
            assert_eq!(fs::read_to_string(&path).unwrap(), invalid);
        }

        let journal = "svc|DiagTrack|auto\r\nsvc|DiagTrack|demand\r\n";
        fs::write(&path, journal).unwrap();
        assert!(undo_journal(&path, fs::read_to_string(&path), |_| false).is_err());
        assert_eq!(fs::read_to_string(&path).unwrap(), journal);

        let mut modes = Vec::new();
        undo_journal(&path, fs::read_to_string(&path), |entry| {
            let UndoEntry::Service { mode, .. } = entry else { panic!("unexpected entry") };
            modes.push(mode.to_owned());
            true
        }).unwrap();
        assert_eq!(modes, ["demand", "auto"]);
        assert!(!path.exists());
        fs::remove_dir(dir).unwrap();
    }

    #[test]
    fn defender_undo_can_retry_after_only_one_exclusion_was_removed() {
        let mut present = [true, true];
        let mut restore = |index: usize, interrupted: bool| {
            let (kind, value) = [("Path", r"C:\Build"), ("Process", "build.exe")][index];
            restore_defender_exclusion(kind, value, |script| {
                if script.starts_with("Remove-MpPreference") {
                    let removed = present[index] && !interrupted;
                    if removed {
                        present[index] = false;
                    }
                    (removed, String::new())
                } else {
                    assert!(script.starts_with("$p=Get-MpPreference -ErrorAction Stop;"));
                    assert!(script.contains("HideExclusionsFromLocalAdmins") && script.contains("$visibility.Value -eq 0"));
                    assert!(script.contains(&format!(".Exclusion{kind} -notcontains {}", psq(value))));
                    (true, if present[index] { "" } else { "absent\r\n" }.into())
                }
            })
        };

        assert!(restore(0, false));
        assert!(!restore(1, true));
        assert!(restore(0, false));
        assert!(restore(1, false));
        assert_eq!(present, [false, false]);
    }

    #[test]
    fn powershell_stops_at_a_missing_cmdlet() {
        assert!(!ps("$p=Get-NoSuchCmdletWinrust -ErrorAction Stop; $p.ExclusionPath").0);
        assert!(ps("$p=1; $p").0);
    }

    #[test]
    fn defender_undo_does_not_accept_absence_from_a_failed_query() {
        assert!(!restore_defender_exclusion("Path", r"C:\Build", |script| {
            let output = if script.starts_with("Remove-MpPreference") { "" } else { "absent\r\n" };
            (false, output.into())
        }));
    }

    #[test]
    fn undo_task_only_accepts_explicitly_confirmed_absence() {
        let task = r"\Vendor\Update";
        assert!(task_is_missing(task, |script| {
            assert!(script.contains(r"GetFolder('\Vendor').GetTask('Update')"));
            (true, "absent\r\n".into())
        }));
        assert!(!task_is_missing(task, |_| (true, String::new())));
        assert!(!task_is_missing(task, |_| (false, "absent".into())));
    }

    #[test]
    fn reads_values_and_start_modes_natively() {
        let nt = r"HKLM\SOFTWARE\Microsoft\Windows NT\CurrentVersion";
        assert!(matches!(reg_val(nt, "CurrentMajorVersionNumber"), Val::Dword(d) if d >= 10));
        assert_eq!(reg_val(nt, "ProductName"), Val::Other, "REG_SZ is not ours to overwrite");
        assert_eq!(reg_val(nt, "no-such-value-winrust"), Val::Missing);
        // the native start mode agrees with what sc.exe (the old way) reports, for every service debloat touches.
        // sc.exe translates the field name (START_TYPE is TIPO_INICIO on a Spanish Windows) but not the value
        // ("2   AUTO_START"), so the line is found by its value: a number, then the mode.
        for (svc, _) in services().into_iter().chain(upd_services()).chain(kill_services()).chain(watermark_services()) {
            let (ok, out) = run("sc.exe", &["qc", svc]);
            let line = out
                .lines()
                .find(|l| {
                    ok && l.split_once(':').is_some_and(|(_, v)| {
                        v.trim_start().starts_with(|c: char| c.is_ascii_digit()) && (v.contains("_START") || v.contains("DISABLED"))
                    })
                })
                .unwrap_or("");
            let sc = if line.contains("DISABLED") { Some("disabled") } else if line.contains("DEMAND_START") { Some("demand") } else if line.contains("AUTO_START") { Some(if line.contains("DELAYED") { "delayed-auto" } else { "auto" }) } else { None };
            assert_eq!(start_mode(svc), sc, "{svc}");
        }
    }

    #[test]
    fn every_registry_item_is_hkcu_or_hklm_and_unique() {
        let mut seen = std::collections::HashSet::new();
        for (k, v, _, _) in regs().into_iter().chain(ntfs_regs()).chain(bg_regs()).chain(vbs_regs()).chain(watermark_regs()).chain(hibernate_regs()) {
            assert!(k.starts_with("HKLM\\") || k.starts_with("HKCU\\"), "{k}");
            assert!(seen.insert((k, v)), "duplicate {k} {v}");
        }
    }

    #[test]
    fn task_names_from_schtasks_csv() {
        let csv = "\r\n\"\\Adobe Acrobat Update Task\",\"21.11.2026 10:00:00\",\"Готово\"\r\n\"\\Mozilla\\Firefox Background Update 308046B0AF4A39CB\",\"N/A\",\"Ready\"\r\n\"\\Mozilla\\Firefox Background Update 308046B0AF4A39CB\",\"N/A\",\"Ready\"\r\nINFO: x\r\n";
        assert_eq!(parse_task_names(csv), vec![r"\Adobe Acrobat Update Task", r"\Mozilla\Firefox Background Update 308046B0AF4A39CB"]);
    }

    #[test]
    fn steam_library_paths() {
        let vdf = "\"libraryfolders\"\n{\n\t\"0\"\n\t{\n\t\t\"path\"\t\t\"C:\\\\Program Files (x86)\\\\Steam\"\n\t}\n\t\"1\"\n\t{\n\t\t\"path\"\t\t\"D:\\\\SteamLibrary\"\n\t}\n}";
        assert_eq!(parse_vdf_paths(vdf), vec![r"C:\Program Files (x86)\Steam", r"D:\SteamLibrary"]);
    }

    #[test]
    fn undo_refuses_what_debloat_never_changes() {
        for ours in [
            "svc|DiagTrack|auto",
            r"reg|HKLM\SOFTWARE\Policies\Microsoft\Windows\DataCollection|AllowTelemetry|-",
            r"task|\Adobe Acrobat Update Task",
            r"newtask|\WinRust\Update apps",
            "svc|Spooler|auto",
            "svc|edgeupdate|auto",
            "svc|sppsvc|delayed-auto",
            r"reg|HKCU\Control Panel\Desktop|PaintDesktopVersion|-",
            r"reg|HKLM\SOFTWARE\Microsoft\Windows NT\CurrentVersion\SoftwareProtectionPlatform|Manual|-",
            r"task|\Microsoft\Windows\SoftwareProtectionPlatform\SvcRestartTask",
            "hib|off",
            "pwr|ac|0x00000001",
            r"shortcut|C:\Users\me\Desktop\Hibernate.lnk",
        ] {
            assert!(known(&parse_undo_line(ours).unwrap()), "{ours}");
        }
        for planted in ["svc|WinDefend|disabled", r"reg|HKLM\SOFTWARE\Microsoft\Windows\CurrentVersion\Policies\System|EnableLUA|0", r"task|\Microsoft\x", r"newtask|\Microsoft\x", r"shortcut|C:\Windows\System32\cmd.exe"] {
            // the shortcut is rejected already at parse time; the rest parse but are not ours
            assert!(!parse_undo_line(planted).is_some_and(|e| known(&e)), "{planted}");
        }
    }

    #[test]
    fn hosts_keeps_bytes_that_are_not_utf8() {
        let path = env::temp_dir().join(format!("winrust-hosts-{}", std::process::id()));
        fs::write(&path, b"# \xcf\xf0\r\n").unwrap();
        write_hosts(&path, &read_hosts(&path).unwrap()).unwrap();
        assert_eq!(fs::read(&path).unwrap(), b"# \xcf\xf0\r\n");
        fs::remove_file(path).unwrap();
    }

    #[test]
    fn hosts_block_round_trips() {
        let orig = "# Copyright\r\n127.0.0.1 localhost\r\n";
        let with = format!("{}\r\n\r\n{}", orig.trim_end(), hosts_block());
        assert_eq!(strip_block(&with), "# Copyright\r\n127.0.0.1 localhost\r\n");
        let with_tail = format!("{with}10.0.0.1 nas\r\n");
        assert_eq!(strip_block(&with_tail), "# Copyright\r\n127.0.0.1 localhost\r\n10.0.0.1 nas\r\n");
        assert_eq!(strip_block(&hosts_block()), "");
        assert_eq!(strip_block(orig), orig);
    }

    #[test]
    fn block_list_is_clean() {
        let mut seen = std::collections::HashSet::new();
        for d in BLOCK {
            assert!(seen.insert(*d), "duplicate {d}");
            assert!(!d.contains(' ') && d.contains('.'), "{d}");
            for ms in ["microsoft", "windows", "msn.com", "live.com", "bing.com", "office", "skype", "xbox"] {
                assert!(!d.contains(ms), "Microsoft domain {d}: Defender flags it");
            }
        }
    }

    #[test]
    fn groups_parse_and_have_own_files() {
        let gs = ["updaters", "defender", "ntfs", "dns", "background", "vbs", "services", "hibernate", "watermark"].map(|g| Group::parse(g).unwrap());
        let files: std::collections::HashSet<_> = gs.iter().map(|g| g.file()).chain([Group::Base.file()]).collect();
        assert_eq!(files.len(), 10);
        assert_eq!(Group::parse("x"), None);
    }

    #[test]
    fn power_button_undo_accepts_only_legal_actions() {
        assert!(matches!(parse_undo_line("pwr|ac|0x00000002"), Some(UndoEntry::PowerButton { side: "ac", value: 2 })));
        assert!(matches!(parse_undo_line("pwr|dc|2"), Some(UndoEntry::PowerButton { side: "dc", value: 2 })));
        for bad in ["pwr|ac|4", "pwr|ac|255", "pwr|xx|2", "pwr|ac|", "pwr|ac|garbage"] {
            assert!(parse_undo_line(bad).is_none(), "{bad}");
        }
    }

    #[test]
    fn shortcut_undo_accepts_only_our_own_file_on_a_desktop() {
        assert!(shortcut_undo_ok(r"C:\Users\me\Desktop\Hibernate.lnk"));
        assert!(shortcut_undo_ok(r"C:\Users\me\OneDrive\Desktop\Hibernate.lnk"));
        assert!(shortcut_undo_ok(r"C:\Users\Public\Desktop\Hibernate.lnk"));
        for bad in [r"C:\Windows\System32\cmd.exe", r"C:\Users\me\Desktop\evil.lnk", r"C:\Users\me\Documents\Hibernate.lnk", r"C:\Users\me\Hibernate.lnk", ""] {
            assert!(!shortcut_undo_ok(bad), "{bad}");
        }
    }

    #[test]
    fn updaters_require_winget_before_disabling_anything() {
        assert!(can_replace_updaters(false).is_err());
        assert!(can_replace_updaters(true).is_ok());
    }
}
