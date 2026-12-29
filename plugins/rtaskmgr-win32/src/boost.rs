//! Страница «Твикеры»: профили «Игра»/«Работа», кэш памяти, лишние процессы оболочки и группы debloat
//! (апдейтеры, исключения Defender, NTFS, блокировка рекламы в hosts, фоновая работа, VBS). Всё обратимо; долгие действия идут в фоновом потоке,
//! результат забирает такт окна (`take_done`).
use crate::sys;
use std::{
    fs,
    os::windows::process::CommandExt,
    path::{Path, PathBuf},
    process::Command,
    ptr::null_mut,
    sync::Mutex,
};
use winapi::shared::minwindef::HKEY;
use winapi::um::{winnt::{KEY_READ, REG_SZ}, winreg::*};

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum Id {
    Game,
    Work,
    MemNow,
    MemAuto,
    TempNow,
    FastCopy,
    Shell,
    Updaters,
    Defender,
    DefenderOff,
    Ntfs,
    Dns,
    Background,
    Vbs,
    PauseUpd,
    SvcKill,
    Hibernate,
    Watermark,
}

pub const ALL: [Id; 18] = [Id::Game, Id::Work, Id::MemNow, Id::MemAuto, Id::TempNow, Id::FastCopy, Id::Shell, Id::Updaters, Id::Defender, Id::DefenderOff, Id::SvcKill, Id::Ntfs, Id::Dns, Id::Background, Id::Vbs, Id::PauseUpd, Id::Hibernate, Id::Watermark];

impl Id {
    pub fn key(self) -> &'static str {
        match self {
            Id::Game => "game",
            Id::Work => "work",
            Id::MemNow => "memnow",
            Id::MemAuto => "memauto",
            Id::Shell => "shell",
            Id::Updaters => "updaters",
            Id::Defender => "defender",
            Id::Ntfs => "ntfs",
            Id::Dns => "dns",
            Id::Background => "background",
            Id::Vbs => "vbs",
            Id::TempNow => "tempnow",
            Id::FastCopy => "fastcopy",
            Id::DefenderOff => "defenderoff",
            Id::PauseUpd => "pauseupd",
            Id::SvcKill => "services",
            Id::Hibernate => "hibernate",
            Id::Watermark => "watermark",
        }
    }
    pub fn from_key(k: &str) -> Option<Id> {
        ALL.iter().copied().find(|i| i.key() == k)
    }
    pub fn title(self) -> &'static str {
        match self {
            Id::Game => t!("Профиль «Игра»", "'Game' profile", ja: "「ゲーム」プロファイル", pt: "Perfil 'Jogo'", zh: "「游戏」配置", es: "Perfil «Juego»", de: "Profil „Spiel“", fr: "Profil « Jeu »", tr: "'Oyun' profili", tw: "「遊戲」設定檔", uk: "Профіль «Гра»"),
            Id::Work => t!("Профиль «Работа»", "'Work' profile", ja: "「作業」プロファイル", pt: "Perfil 'Trabalho'", zh: "「工作」配置", es: "Perfil «Trabajo»", de: "Profil „Arbeit“", fr: "Profil « Travail »", tr: "'İş' profili", tw: "「工作」設定檔", uk: "Профіль «Робота»"),
            Id::MemNow => t!("Очистить кэш памяти сейчас", "Clear memory cache now", ja: "メモリ キャッシュを今すぐクリア", pt: "Limpar o cache de memória agora", zh: "立即清理内存缓存", es: "Vaciar la caché de memoria ahora", de: "Arbeitsspeicher-Cache jetzt leeren", fr: "Vider le cache mémoire maintenant", tr: "Bellek önbelleğini şimdi temizle", tw: "立即清除記憶體快取", uk: "Очистити кеш пам'яті зараз"),
            Id::MemAuto => t!("Очищать кэш памяти при нехватке", "Clear memory cache when it runs short", ja: "メモリ不足時にメモリ キャッシュをクリア", pt: "Limpar o cache de memória quando ele ficar escasso", zh: "内存不足时清理内存缓存", es: "Vaciar la caché de memoria cuando falte", de: "Arbeitsspeicher-Cache leeren, wenn der Speicher knapp wird", fr: "Vider le cache mémoire lorsque la mémoire disponible devient insuffisante", tr: "Bellek azalınca önbelleği temizle", tw: "記憶體不足時自動清除快取", uk: "Очищувати кеш пам'яті за нестачі"),
            Id::Shell => t!("Не запускать лишние процессы оболочки", "Block unneeded shell processes", ja: "不要なシェル プロセスをブロック", pt: "Bloquear processos de shell desnecessários", zh: "阻止不需要的外壳进程", es: "Bloquear procesos del shell innecesarios", de: "Unnötige Shell-Prozesse blockieren", fr: "Bloquer les processus shell inutiles", tr: "Gereksiz kabuk işlemlerini engelle", tw: "封鎖不需要的殼層處理程序", uk: "Не запускати зайві процеси оболонки"),
            Id::Updaters => t!("Один обновлятор через winget", "One updater through winget", ja: "winget による一括アップデーター", pt: "Um único atualizador via winget", zh: "通过 winget 统一更新", es: "Un solo actualizador mediante winget", de: "Ein Updater über winget", fr: "Un seul programme de mise à jour via winget", tr: "winget ile tek güncelleyici", tw: "透過 winget 統一更新", uk: "Один засіб оновлення через winget"),
            Id::Defender => t!("Исключения Defender для сборок и игр", "Defender exclusions for builds and games", ja: "ビルドとゲーム用の Defender 除外", pt: "Exclusões do Defender para compilações e jogos", zh: "为编译和游戏添加 Defender 排除项", es: "Exclusiones de Defender para compilaciones y juegos", de: "Defender-Ausnahmen für Builds und Spiele", fr: "Exclusions Defender pour les compilations et les jeux", tr: "Derleme ve oyunlar için Defender istisnaları", tw: "為建置與遊戲新增 Defender 排除項目", uk: "Виключення Defender для збірок та ігор"),
            Id::Ntfs => t!("Быстрее NTFS", "Faster NTFS", ja: "高速 NTFS", pt: "NTFS mais rápido", zh: "加速 NTFS", es: "NTFS más rápido", de: "Schnelleres NTFS", fr: "NTFS plus rapide", tr: "Daha hızlı NTFS", tw: "加速 NTFS", uk: "Швидша NTFS"),
            Id::Dns => t!("Блокировать рекламу (hosts)", "Block ads (hosts)", ja: "広告をブロック (hosts)", pt: "Bloquear anúncios (hosts)", zh: "拦截广告（hosts）", es: "Bloquear anuncios (hosts)", de: "Werbung blockieren (hosts)", fr: "Bloquer les publicités (fichier hosts)", tr: "Reklamları engelle (hosts)", tw: "封鎖廣告（hosts）", uk: "Блокувати рекламу (hosts)"),
            Id::Background => t!("Меньше фоновой работы", "Less background work", ja: "バックグラウンド処理を減らす", pt: "Menos trabalho em segundo plano", zh: "减少后台活动", es: "Menos trabajo en segundo plano", de: "Weniger Hintergrundarbeit", fr: "Réduire les tâches en arrière-plan", tr: "Arka planda daha az işlem", tw: "減少背景作業", uk: "Менше фонової роботи"),
            Id::Vbs => t!("Выключить VBS и целостность памяти", "Turn off VBS and memory integrity", ja: "VBS とメモリ整合性をオフ", pt: "Desligar VBS e integridade de memória", zh: "关闭 VBS 和内存完整性", es: "Desactivar VBS e integridad de memoria", de: "VBS und Speicherintegrität ausschalten", fr: "Désactiver VBS et l’intégrité de la mémoire", tr: "VBS ve bellek bütünlüğünü kapat", tw: "關閉 VBS 與記憶體完整性", uk: "Вимкнути VBS і цілісність пам'яті"),
            Id::TempNow => t!("Очистить временные файлы сейчас", "Clean temp files now", ja: "テンポラリ ファイルを今すぐ整理", pt: "Limpar arquivos temporários agora", zh: "立即清理临时文件", es: "Limpiar archivos temporales ahora", de: "Temp-Dateien jetzt bereinigen", fr: "Nettoyer les fichiers temporaires maintenant", tr: "Geçici dosyaları şimdi temizle", tw: "立即清理暫存檔案", uk: "Очистити тимчасові файли зараз"),
            Id::FastCopy => t!("Быстрая передача файлов", "Fast file transferring", ja: "高速ファイル転送", pt: "Transferência rápida de arquivos", zh: "快速文件传输", es: "Transferencia rápida de archivos", de: "Schnelle Dateiübertragung", fr: "Transfert rapide de fichiers", tr: "Hızlı dosya aktarımı", tw: "快速檔案傳輸", uk: "Швидке передавання файлів"),
            Id::DefenderOff => t!("Выключить защиту Defender", "Turn off Defender protection", ja: "Defender 保護をオフ", pt: "Desativar a proteção do Defender", zh: "关闭 Defender 防护", es: "Desactivar la protección de Defender", de: "Defender-Schutz ausschalten", fr: "Désactiver la protection Defender", tr: "Defender korumasını kapat", tw: "關閉 Defender 防護", uk: "Вимкнути захист Defender"),
            Id::PauseUpd => t!("Приостановить обновления до 2070", "Pause updates until 2070", ja: "2070 年まで更新を一時停止", pt: "Pausar atualizações até 2070", zh: "暂停更新至 2070 年", es: "Pausar las actualizaciones hasta 2070", de: "Updates bis 2070 pausieren", fr: "Suspendre les mises à jour jusqu’en 2070", tr: "Güncellemeleri 2070'e kadar duraklat", tw: "暫停更新至 2070 年", uk: "Призупинити оновлення до 2070"),
            Id::SvcKill => t!("Отключить лишние службы", "Services debloater", ja: "不要なサービスを無効化", pt: "Desativar serviços desnecessários", zh: "关闭多余服务", es: "Desactivar servicios innecesarios", de: "Überflüssige Dienste deaktivieren", fr: "Désactiver les services superflus", tr: "Gereksiz hizmetleri kapat", tw: "關閉多餘服務", uk: "Вимкнути зайві служби"),
            Id::Hibernate => t!("Спящий режим везде", "Hibernate everywhere", ja: "どこでも休眠", pt: "Hibernar em todo lugar", zh: "休眠全覆盖", es: "Hibernar en todo", de: "Überall Ruhezustand", fr: "Veille prolongée partout", tr: "Her yerde hazırda bekleme", tw: "休眠全覆盖", uk: "Сплячий режим всюди"),
            Id::Watermark => t!("Убрать надпись «Активируйте Windows»", "Remove the 'Activate Windows' watermark", ja: "「Windows のライセンス認証」の文字を消す", pt: "Remover o texto 'Ativar Windows'", zh: "去掉“激活 Windows”水印", es: "Quitar el texto 'Activar Windows'", de: "Das „Windows aktivieren“-Wasserzeichen entfernen", fr: "Supprimer le texte « Activer Windows »", tr: "'Windows'u Etkinleştir' filigranını kaldır", tw: "移除「啟用 Windows」浮水印", uk: "Прибрати напис «Активуйте Windows»"),
        }
    }
    pub fn desc(self) -> &'static str {
        match self {
            Id::Game => t!("Останавливает Windows Update, BITS, оптимизацию доставки, печать, телеметрию; закрывает OneDrive, Teams, Dropbox, Google Drive, Phone Link, виджеты; пока профиль включён, фоновые программы, занявшие больше половины ядра, переходят в режим эффективности (нужна панель topbar). «Выключить» всё запускает обратно.", "Stops Windows Update, BITS, Delivery Optimization, printing, telemetry; closes OneDrive, Teams, Dropbox, Google Drive, Phone Link, widgets; while it is on, background programs that use over half a core get efficiency mode (needs the topbar). 'Disable' starts everything again.", ja: "Windows Update、BITS、配信の最適化、印刷、テレメトリを停止し、OneDrive、Teams、Dropbox、Google Drive、スマートフォン連携、ウィジェットを終了します。有効な間、コアの半分以上を使うバックグラウンドのプログラムは効率モードになります (topbar が必要)。「無効にする」とすべて再開します。", pt: "Para o Windows Update, o BITS, a Otimização de Entrega, a impressão e a telemetria; fecha OneDrive, Teams, Dropbox, Google Drive, Phone Link e widgets; enquanto ativo, programas em segundo plano que usam mais de meio núcleo entram no modo de eficiência (requer a topbar). 'Desativar' inicia tudo de novo.", zh: "停止 Windows Update、BITS、传递优化、打印、遥测；关闭 OneDrive、Teams、Dropbox、Google Drive、手机连接、小组件；开启期间，占用超过半个核心的后台程序会进入效率模式（需要 topbar）。「禁用」会重新启动所有项目。", es: "Detiene Windows Update, BITS, Optimización de distribución, la impresión y la telemetría; cierra OneDrive, Teams, Dropbox, Google Drive, Vínculo móvil y los widgets; mientras está activo, los programas en segundo plano que usan más de medio núcleo pasan al modo de eficiencia (necesita topbar). «Deshabilitar» lo vuelve a iniciar todo.", de: "Beendet Windows Update, BITS, Übermittlungsoptimierung, Drucken und Telemetrie; schließt OneDrive, Teams, Dropbox, Google Drive, Phone Link und Widgets; solange das Profil aktiv ist, erhalten Hintergrundprogramme, die mehr als einen halben Kern nutzen, den Effizienzmodus (erfordert topbar). „Deaktivieren“ startet alles wieder.", fr: "Arrête Windows Update, BITS, Delivery Optimization, l’impression et la télémétrie ; ferme OneDrive, Teams, Dropbox, Google Drive, Phone Link et les widgets. Tant que cette option est activée, les programmes en arrière-plan qui utilisent plus d’un demi-cœur passent en mode efficacité (nécessite la topbar). « Désactiver » redémarre tous les services et programmes.", tr: "Windows Update, BITS, Teslim İyileştirme, yazdırma ve telemetriyi durdurur; OneDrive, Teams, Dropbox, Google Drive, Telefon Bağlantısı ve widget'ları kapatır. Açıkken yarım çekirdekten fazla kullanan arka plan programları verimlilik moduna alınır (topbar gerekir). 'Devre dışı bırak' her şeyi yeniden başlatır.", tw: "停止 Windows Update、BITS、傳遞最佳化、列印與遙測；關閉 OneDrive、Teams、Dropbox、Google Drive、手機連結與小工具；開啟期間，使用超過半個核心的背景程式會套用效率模式（需搭配 topbar）。點選「停用」會重新啟動所有項目。", uk: "Зупиняє Windows Update, BITS, оптимізацію доставки, друк, телеметрію; закриває OneDrive, Teams, Dropbox, Google Drive, Phone Link, віджети; поки профіль увімкнено, фонові програми, що займають понад половину ядра, переходять у режим ефективності (потрібна панель topbar). «Вимкнути» запускає все назад."),
            Id::Work => t!("Закрывает Steam, Epic, Battle.net, EA, Ubisoft, GOG, Overwolf, Xbox и Game Bar, останавливает их службы. «Выключить» запускает лаунчеры обратно.", "Closes Steam, Epic, Battle.net, EA, Ubisoft, GOG, Overwolf, Xbox and Game Bar, stops their services. 'Disable' starts the launchers again.", ja: "Steam、Epic、Battle.net、EA、Ubisoft、GOG、Overwolf、Xbox、Game Bar を終了し、それらのサービスを停止します。「無効にする」とランチャーを再び起動します。", pt: "Fecha Steam, Epic, Battle.net, EA, Ubisoft, GOG, Overwolf, Xbox e Game Bar e para os serviços deles. 'Desativar' inicia os lançadores de novo.", zh: "关闭 Steam、Epic、Battle.net、EA、Ubisoft、GOG、Overwolf、Xbox 和 Game Bar，并停止其服务。「禁用」会重新启动这些启动器。", es: "Cierra Steam, Epic, Battle.net, EA, Ubisoft, GOG, Overwolf, Xbox y Game Bar, y detiene sus servicios. «Deshabilitar» vuelve a abrir los lanzadores.", de: "Schließt Steam, Epic, Battle.net, EA, Ubisoft, GOG, Overwolf, Xbox und Game Bar und beendet deren Dienste. „Deaktivieren“ startet die Launcher wieder.", fr: "Ferme Steam, Epic, Battle.net, EA, Ubisoft, GOG, Overwolf, Xbox et Game Bar, et arrête leurs services. « Désactiver » relance les lanceurs.", tr: "Steam, Epic, Battle.net, EA, Ubisoft, GOG, Overwolf, Xbox ve Game Bar'ı kapatıp hizmetlerini durdurur. 'Devre dışı bırak' başlatıcıları geri açar.", tw: "關閉 Steam、Epic、Battle.net、EA、Ubisoft、GOG、Overwolf、Xbox 與 Game Bar，並停止其相關服務。點選「停用」會重新啟動這些啟動器。", uk: "Закриває Steam, Epic, Battle.net, EA, Ubisoft, GOG, Overwolf, Xbox та Game Bar, зупиняє їхні служби. «Вимкнути» запускає лаунчери знову."),
            Id::MemNow => t!("Сбрасывает список standby (кэш файлов, который никто не держит), как ISLC. Помогает от рывков в играх, когда свободной памяти нет.", "Drops the standby list (cached file data nobody holds), like ISLC. Helps against stutter in games when no memory is free.", ja: "ISLC のように、スタンバイ リスト (誰も使っていないキャッシュ済みのファイル データ) を破棄します。空きメモリがないときのゲームのカクつきに効果があります。", pt: "Descarta a lista de espera (dados de arquivos em cache que ninguém usa), como o ISLC. Ajuda contra engasgos em jogos quando não há memória livre.", zh: "清空备用列表（无人持有的缓存文件数据），类似 ISLC。在没有可用内存时有助于缓解游戏卡顿。", es: "Vacía la lista en espera (datos de archivos en caché que nadie usa), como ISLC. Ayuda contra los tirones en juegos cuando no queda memoria libre.", de: "Leert die Standby-Liste (zwischengespeicherte Dateidaten, die niemand hält), wie ISLC. Hilft gegen Ruckeln in Spielen, wenn kein Speicher frei ist.", fr: "Vide la liste d’attente (données de fichiers en cache non utilisées), comme ISLC. Réduit les saccades dans les jeux lorsque la mémoire libre est épuisée.", tr: "ISLC gibi standby listesini (kimsenin kullanmadığı önbellek verisi) temizler. Boş bellek azaldığında oyun takılmalarını azaltabilir.", tw: "清空待命清單（無人持有的快取檔案資料），類似 ISLC。當可用記憶體不足時，有助於減少遊戲卡頓。", uk: "Скидає список standby (кеш файлів, який ніхто не утримує), як ISLC. Допомагає від ривків в іграх, коли немає вільної пам'яті."),
            Id::MemAuto => t!("Панель topbar каждые 10 с проверяет память и сбрасывает кэш, если свободно меньше 5% (не меньше 512 МБ), а кэш больше 1 ГБ; не чаще раза в минуту.", "The topbar checks memory every 10 s and drops the cache when less than 5% (at least 512 MB) is free and the cache holds over 1 GB; at most once a minute.", ja: "topbar は 10 秒ごとにメモリを確認し、空きが 5% (最低 512 MB) 未満でキャッシュが 1 GB を超えているときにキャッシュを破棄します。最大で 1 分に 1 回です。", pt: "A topbar verifica a memória a cada 10 s e descarta o cache quando há menos de 5% livre (no mínimo 512 MB) e o cache passa de 1 GB; no máximo uma vez por minuto.", zh: "topbar 每 10 秒检查一次内存，当可用内存低于 5%（至少 512 MB）且缓存超过 1 GB 时清理缓存；每分钟最多一次。", es: "La topbar revisa la memoria cada 10 s y vacía la caché cuando queda libre menos del 5% (al menos 512 MB) y la caché ocupa más de 1 GB; como mucho una vez por minuto.", de: "topbar prüft alle 10 s den Speicher und leert den Cache, wenn weniger als 5 % (mindestens 512 MB) frei sind und der Cache über 1 GB groß ist; höchstens einmal pro Minute.", fr: "La topbar vérifie la mémoire toutes les 10 s et vide le cache lorsqu’il reste moins de 5 % de mémoire libre (au moins 512 Mo) et que le cache dépasse 1 Go ; au maximum une fois par minute.", tr: "topbar belleği 10 saniyede bir kontrol eder; boş alan %5'in (en az 512 MB) altındaysa ve önbellek 1 GB'ı aşıyorsa en fazla dakikada bir temizler.", tw: "topbar 每 10 秒檢查一次記憶體，當可用記憶體低於 5%（至少 512 MB）且快取超過 1 GB 時自動清除快取；每分鐘最多執行一次。", uk: "Панель topbar кожні 10 с перевіряє пам'ять і скидає кеш, якщо вільно менше 5% (щонайменше 512 МБ), а кеш перевищує 1 ГБ; не частіше разу на хвилину."),
            Id::Shell => t!("Меню «Пуск» Windows, виджеты и Связь с телефоном не запускаются (их заменяет topbar). Уведомления и ввод текста не трогаются.", "The Windows Start menu, widgets and Phone Link do not start (topbar replaces them). Notifications and text input are not touched.", ja: "Windows のスタート メニュー、ウィジェット、スマートフォン連携は起動しません (topbar が代わりを務めます)。通知とテキスト入力には影響しません。", pt: "O menu Iniciar do Windows, os widgets e o Phone Link não iniciam (a topbar os substitui). Notificações e entrada de texto não são afetadas.", zh: "Windows 开始菜单、小组件和手机连接不会启动（由 topbar 取代）。通知和文本输入不受影响。", es: "No se inician el menú Inicio de Windows, los widgets ni Vínculo móvil (la topbar los reemplaza). No se tocan las notificaciones ni la entrada de texto.", de: "Das Windows-Startmenü, Widgets und Phone Link starten nicht (topbar ersetzt sie). Benachrichtigungen und Texteingabe bleiben unberührt.", fr: "Le menu Démarrer de Windows, les widgets et Phone Link ne démarrent pas (la topbar les remplace). Les notifications et la saisie de texte ne sont pas affectées.", tr: "Windows Başlat menüsü, widget'lar ve Telefon Bağlantısı açılmaz (yerlerini topbar alır). Bildirimlere ve metin girişine dokunulmaz.", tw: "Windows 開始功能表、小工具與手機連結將不會啟動（由 topbar 取代）。通知與文字輸入不受影響。", uk: "Меню «Пуск» Windows, віджети та Зв'язок із телефоном не запускаються (їх замінює topbar). Сповіщення та введення тексту не зачіпаються."),
            Id::Updaters => t!("Отключает службы и задачи обновления Adobe, Mozilla, Dropbox, CCleaner, Opera, Apple, Zoom, OneDrive; раз в неделю winget обновляет все программы. Браузеры обновляются сами, как раньше.", "Disables updater services and tasks of Adobe, Mozilla, Dropbox, CCleaner, Opera, Apple, Zoom, OneDrive; winget updates every app once a week. Browsers keep updating themselves.", ja: "Adobe、Mozilla、Dropbox、CCleaner、Opera、Apple、Zoom、OneDrive のアップデーター サービスとタスクを無効にし、winget がすべてのアプリを週に 1 回更新します。ブラウザーは引き続き自動更新されます。", pt: "Desativa os serviços e tarefas de atualização de Adobe, Mozilla, Dropbox, CCleaner, Opera, Apple, Zoom e OneDrive; o winget atualiza todos os apps uma vez por semana. Os navegadores continuam se atualizando sozinhos.", zh: "禁用 Adobe、Mozilla、Dropbox、CCleaner、Opera、Apple、Zoom、OneDrive 的更新服务和任务；winget 每周更新一次所有应用。浏览器会自行更新。", es: "Desactiva los servicios y tareas de actualización de Adobe, Mozilla, Dropbox, CCleaner, Opera, Apple, Zoom y OneDrive; winget actualiza todas las apps una vez por semana. Los navegadores siguen actualizándose solos.", de: "Deaktiviert Updater-Dienste und -Aufgaben von Adobe, Mozilla, Dropbox, CCleaner, Opera, Apple, Zoom und OneDrive; winget aktualisiert alle Apps einmal pro Woche. Browser aktualisieren sich weiterhin selbst.", fr: "Désactive les services et tâches de mise à jour d’Adobe, Mozilla, Dropbox, CCleaner, Opera, Apple, Zoom et OneDrive ; winget met à jour chaque application une fois par semaine. Les navigateurs continuent à se mettre à jour eux-mêmes.", tr: "Adobe, Mozilla, Dropbox, CCleaner, Opera, Apple, Zoom ve OneDrive güncelleme hizmetleri/görevleri kapatılır; winget haftada bir tüm uygulamaları günceller. Tarayıcılar kendini güncellemeye devam eder.", tw: "停用 Adobe、Mozilla、Dropbox、CCleaner、Opera、Apple、Zoom、OneDrive 的更新服務與排程工作；改由 winget 每週統一更新所有應用程式。瀏覽器仍會自行更新。", uk: "Вимикає служби та завдання оновлення Adobe, Mozilla, Dropbox, CCleaner, Opera, Apple, Zoom, OneDrive; раз на тиждень winget оновлює всі програми. Браузери оновлюються самі, як раніше."),
            Id::Defender => t!("Defender перестаёт проверять кэши cargo, rustup, npm, pip, NuGet, Gradle и библиотеки Steam/Epic, а также cargo.exe и rustc.exe. Сборка и загрузка игр быстрее, но эти папки не сканируются.", "Defender stops scanning the caches of cargo, rustup, npm, pip, NuGet, Gradle and the Steam/Epic libraries, and cargo.exe and rustc.exe. Builds and game loading get faster, but those folders are not scanned.", ja: "Defender は cargo、rustup、npm、pip、NuGet、Gradle、Steam/Epic ライブラリのキャッシュと、cargo.exe および rustc.exe のスキャンを停止します。ビルドとゲームの読み込みが速くなりますが、これらのフォルダーはスキャンされません。", pt: "O Defender deixa de verificar os caches de cargo, rustup, npm, pip, NuGet, Gradle e as bibliotecas do Steam/Epic, além de cargo.exe e rustc.exe. Compilações e carregamento de jogos ficam mais rápidos, mas essas pastas não são verificadas.", zh: "Defender 将不再扫描 cargo、rustup、npm、pip、NuGet、Gradle 的缓存以及 Steam/Epic 库，还有 cargo.exe 和 rustc.exe。编译和游戏加载会更快，但这些文件夹不会被扫描。", es: "Defender deja de analizar las cachés de cargo, rustup, npm, pip, NuGet y Gradle, las bibliotecas de Steam/Epic, y cargo.exe y rustc.exe. Las compilaciones y la carga de juegos se aceleran, pero esas carpetas no se analizan.", de: "Defender prüft die Caches von cargo, rustup, npm, pip, NuGet und Gradle sowie die Steam-/Epic-Bibliotheken und cargo.exe und rustc.exe nicht mehr. Builds und das Laden von Spielen werden schneller, aber diese Ordner werden nicht gescannt.", fr: "Defender cesse d’analyser les caches de cargo, rustup, npm, pip, NuGet et Gradle, les bibliothèques Steam/Epic, ainsi que cargo.exe et rustc.exe. Les compilations et le chargement des jeux sont plus rapides, mais ces dossiers ne sont plus analysés.", tr: "Defender; cargo, rustup, npm, pip, NuGet, Gradle önbelleklerini, Steam/Epic kitaplıklarını ve cargo.exe/rustc.exe dosyalarını taramaz. Derleme ve oyun açılışı hızlanabilir ama bu konumlar taranmaz.", tw: "Defender 將停止掃描 cargo、rustup、npm、pip、NuGet、Gradle 的快取、Steam/Epic 遊戲庫，以及 cargo.exe 與 rustc.exe。編譯與遊戲載入速度會更快，但這些資料夾將不會被掃描。", uk: "Defender перестає перевіряти кеші cargo, rustup, npm, pip, NuGet, Gradle і бібліотеки Steam/Epic, а також cargo.exe і rustc.exe. Збірка та запуск ігор прискорюються, але ці теки не скануються."),
            Id::Ntfs => t!("NTFS не пишет время последнего доступа при каждом чтении и не создаёт короткие имена 8.3. Действует после перезагрузки.", "NTFS stops writing the last-access time on every read and creating 8.3 short names. Takes effect after a reboot.", ja: "NTFS は読み取りのたびに最終アクセス日時を書き込むことと、8.3 形式の短い名前の作成をやめます。再起動後に有効になります。", pt: "O NTFS para de gravar o horário do último acesso a cada leitura e de criar nomes curtos 8.3. Vale após reiniciar.", zh: "NTFS 不再在每次读取时写入最后访问时间，也不再创建 8.3 短名称。重启后生效。", es: "NTFS deja de escribir la hora del último acceso en cada lectura y de crear nombres cortos 8.3. Surte efecto tras reiniciar.", de: "NTFS schreibt bei jedem Lesen nicht mehr den Zeitstempel des letzten Zugriffs und erstellt keine 8.3-Kurznamen. Wirksam nach einem Neustart.", fr: "NTFS cesse d’écrire la date de dernier accès à chaque lecture et de créer des noms courts 8.3. La modification prend effet après redémarrage.", tr: "NTFS her okumada son erişim tarihini yazmayı ve 8.3 kısa adlarını oluşturmayı bırakır. Yeniden başlatınca uygulanır.", tw: "NTFS 將停止在每次讀取時寫入最後存取時間，也不再建立 8.3 短檔名。重新啟動後生效。", uk: "NTFS не записує час останнього доступу під час кожного читання і не створює короткі імена 8.3. Набуде чинності після перезавантаження."),
            Id::Dns => t!("Около 170 рекламных и следящих доменов ведут в никуда через файл hosts (домены Microsoft не трогаются).", "About 170 ad and tracker domains lead nowhere through the hosts file (Microsoft domains are left alone).", ja: "約 170 の広告・トラッカーのドメインを hosts ファイルで無効化します (Microsoft のドメインは対象外)。", pt: "Cerca de 170 domínios de anúncios e rastreadores não levam a lugar nenhum pelo arquivo hosts (domínios da Microsoft são preservados).", zh: "hosts 文件让约 170 个广告和跟踪域名无法访问（Microsoft 域名保持原样）。", es: "Unos 170 dominios de anuncios y rastreadores dejan de llevar a ninguna parte mediante el archivo hosts (los dominios de Microsoft no se tocan).", de: "Etwa 170 Werbe- und Tracker-Domains führen über die hosts-Datei ins Leere (Microsoft-Domains bleiben unberührt).", fr: "Environ 170 domaines publicitaires et de suivi sont redirigés vers nulle part via le fichier hosts (les domaines Microsoft ne sont pas concernés).", tr: "Yaklaşık 170 reklam/izleme alan adı hosts dosyasıyla engellenir (Microsoft alan adlarına dokunulmaz).", tw: "透過 hosts 檔案阻斷約 170 個廣告與追蹤網域（Microsoft 網域保留不動）。", uk: "Близько 170 рекламних і трекінгових доменів спрямовуються в нікуди через файл hosts (домени Microsoft не змінюються)."),
            Id::Background => t!("Приложения Store не работают в фоне (закрытые не присылают уведомлений), Windows не раздаёт обновления другим компьютерам через ваш интернет, программы автозагрузки стартуют без задержки ~10 с.", "Store apps stay out of the background (closed ones send no notifications), Windows does not share updates with other PCs over your connection, startup apps start without the ~10 s delay.", ja: "ストア アプリをバックグラウンドで実行せず (閉じたアプリは通知を送りません)、Windows は回線経由で他の PC と更新を共有せず、スタートアップ アプリは約 10 秒の遅延なしで起動します。", pt: "Apps da Store ficam fora do segundo plano (os fechados não enviam notificações), o Windows não compartilha atualizações com outros PCs pela sua conexão e os apps de inicialização abrem sem o atraso de ~10 s.", zh: "商店应用不在后台运行（已关闭的应用不发送通知），Windows 不通过你的网络向其他电脑分享更新，启动应用不再延迟约 10 秒。", es: "Las apps de la Store no quedan en segundo plano (las cerradas no envían notificaciones), Windows no comparte actualizaciones con otros PC a través de tu conexión y las apps de inicio arrancan sin la espera de ~10 s.", de: "Store-Apps bleiben aus dem Hintergrund heraus (geschlossene senden keine Benachrichtigungen), Windows gibt Updates nicht über Ihre Verbindung an andere PCs weiter, Autostart-Apps starten ohne die Verzögerung von ca. 10 s.", fr: "Les applications du Store restent hors arrière-plan (les applications fermées n’envoient plus de notifications), Windows ne partage pas les mises à jour avec d’autres PC via votre connexion et les applications de démarrage se lancent sans délai d’environ 10 s.", tr: "Store uygulamaları arka planda çalışmaz (kapalıyken bildirim göndermez), Windows bağlantını başka bilgisayarlara güncelleme dağıtmak için kullanmaz, başlangıç uygulamaları yaklaşık 10 saniye beklemeden açılır.", tw: "Microsoft Store 應用程式不在背景執行（關閉後不傳送通知）、Windows 不透過您的網路向其他電腦分享更新，且開機啟動應用程式不再延遲約 10 秒。", uk: "Програми Store не працюють у фоні (закриті не надсилають сповіщень), Windows не роздає оновлення іншим комп'ютерам через ваш інтернет, програми автозавантаження стартують без затримки ~10 с."),
            Id::Vbs => t!("Игры обычно на 5–10% быстрее, но защита ядра от вредоносных драйверов слабее (и Credential Guard, если он был). После перезагрузки. Не действует, если VBS закреплён в UEFI.", "Games are usually 5-10% faster, but the kernel is less protected from malicious drivers (and Credential Guard is off, if it was on). After a reboot. Has no effect when VBS is locked in UEFI.", ja: "ゲームは通常 5～10% 速くなりますが、悪意のあるドライバーからのカーネル保護は弱くなります (Credential Guard も無効)。再起動後に有効。UEFI で VBS がロックされている場合は効果がありません。", pt: "Jogos costumam ficar 5-10% mais rápidos, mas o kernel fica menos protegido contra drivers maliciosos (e o Credential Guard é desligado, se estava ativo). Após reiniciar. Sem efeito se o VBS estiver travado na UEFI.", zh: "游戏通常快 5-10%，但内核对恶意驱动的防护变弱（若启用了 Credential Guard 也会关闭）。重启后生效。若 VBS 在 UEFI 中锁定则无效。", es: "Los juegos suelen ir un 5-10 % más rápido, pero el kernel queda menos protegido frente a controladores maliciosos (y Credential Guard se desactiva, si estaba activo). Tras reiniciar. No tiene efecto si VBS está bloqueado en la UEFI.", de: "Spiele sind meist 5–10 % schneller, aber der Kernel ist weniger gegen schädliche Treiber geschützt (und Credential Guard ist aus, falls es an war). Nach einem Neustart. Ohne Wirkung, wenn VBS in UEFI gesperrt ist.", fr: "Les jeux sont généralement 5 à 10 % plus rapides, mais le noyau est moins protégé contre les pilotes malveillants (et Credential Guard est désactivé s’il était actif). Prend effet après redémarrage. Sans effet si VBS est verrouillé dans l’UEFI.", tr: "Oyunlar genelde %5-10 hızlanır; fakat çekirdek kötü amaçlı sürücülere karşı daha az korunur (açıksa Credential Guard da kapanır). Yeniden başlatınca uygulanır. VBS UEFI'de kilitliyse etkisi yoktur.", tw: "遊戲效能通常可提升 5–10%，但核心對惡意驅動程式的防護會降低（若原本有開啟 Credential Guard 也會一併關閉）。重新啟動後生效。若 UEFI 中已鎖定 VBS 則無效。", uk: "Ігри зазвичай на 5–10% швидші, але захист ядра від шкідливих драйверів слабший (і Credential Guard вимкнено, якщо він був увімкнений). Після перезавантаження. Не діє, якщо VBS закріплено в UEFI."),
            Id::TempNow => t!("Удаляет всё из %TEMP% и C:\\Windows\\Temp без корзины; файлы, занятые запущенными программами, пропускаются. Разовое действие.", "Empties %TEMP% and C:\\Windows\\Temp without the Recycle Bin; files held by running programs are skipped. A one-time action.", ja: "%TEMP% と C:\\Windows\\Temp をごみ箱を経由せず空にします。実行中のプログラムが使用中のファイルはスキップされます。一度きりの操作です。", pt: "Esvazia %TEMP% e C:\\Windows\\Temp sem passar pela Lixeira; arquivos em uso por programas em execução são ignorados. Uma ação única.", zh: "不经过回收站直接清空 %TEMP% 和 C:\\Windows\\Temp；正在被运行中的程序占用的文件会跳过。一次性操作。", es: "Vacía %TEMP% y C:\\Windows\\Temp sin pasar por la Papelera; se omiten los archivos en uso por programas en ejecución. Una acción única.", de: "Leert %TEMP% und C:\\Windows\\Temp ohne den Papierkorb; von laufenden Programmen gehaltene Dateien werden übersprungen. Eine einmalige Aktion.", fr: "Vide %TEMP% et C:\\Windows\\Temp sans passer par la Corbeille ; les fichiers utilisés par des programmes en cours sont ignorés. Action ponctuelle.", tr: "%TEMP% ve C:\\Windows\\Temp'i Geri Dönüşüm Kutusu'na gitmeden boşaltır; çalışan programların kullandığı dosyalar atlanır. Tek seferlik işlem.", tw: "不經資源回收筒直接清空 %TEMP% 與 C:\\Windows\\Temp；執行中程式佔用的檔案會跳過。一次性動作。", uk: "Очищує %TEMP% і C:\\Windows\\Temp без кошика; файли, зайняті запущеними програмами, пропускаються. Одноразова дія."),
            Id::FastCopy => t!("Копирование и вставка идут через движок копирования Windows (как у Проводника) вместо собственного копировщика WinRust. Выключено — как было.", "Copy and paste go through the Windows copy engine (the one Explorer uses) instead of WinRust's own copier. Off — as before.", ja: "コピーと貼り付けが、WinRust 独自のコピーツールではなく Windows のコピーエンジン (エクスプローラーと同じもの) を使うようになります。オフなら従来どおりです。", pt: "Copiar e colar passam a usar o motor de cópia do Windows (o mesmo do Explorador) em vez do copiador próprio do WinRust. Desligado — como antes.", zh: "复制和粘贴改用 Windows 的复制引擎（与文件资源管理器相同），而不是 WinRust 自己的复制器。关闭则保持原样。", es: "Copiar y pegar pasan por el motor de copia de Windows (el que usa el Explorador) en lugar del copiador propio de WinRust. Desactivado: como antes.", de: "Kopieren und Einfügen laufen über die Windows-Kopier-Engine (die des Explorers) statt über WinRusts eigenen Kopierer. Aus — wie bisher.", fr: "Copier et coller passent par le moteur de copie de Windows (celui de l’Explorateur) au lieu du copieur propre de WinRust. Désactivé : comme avant.", tr: "Kopyalama ve yapıştırma, WinRust'un kendi kopyalayıcısı yerine Windows'un kopyalama motorunu (Explorer'ın kullandığını) kullanır. Kapalıyken eskisi gibi.", tw: "複製與貼上改用 Windows 的複製引擎（與檔案總管相同），而非 WinRust 自己的複製器。關閉則維持原狀。", uk: "Копіювання та вставлення йдуть через рушій копіювання Windows (той, що у Проводнику), замість власного копіювальника WinRust. Вимкнено — як було."),
            Id::DefenderOff => t!("Пишет политики и просит Defender отключить защиту в реальном времени. Требуется выключенная защита от подделки; Windows может вернуть защиту сама. Обратимо.", "Writes the policies and asks Defender to turn off real-time protection. Needs Tamper Protection off; Windows may restore it by itself. Reversible.", ja: "ポリシーを書き込み、Defender にリアルタイム保護のオフを求めます。改ざん防止を無効にする必要があります。Windows が自動的に戻すことがあります。元に戻せます。", pt: "Grava as políticas e pede ao Defender para desativar a proteção em tempo real. Requer a Proteção contra Adulteração desligada; o Windows pode restaurá-la sozinho. Reversível.", zh: "写入策略并请求 Defender 关闭实时保护。需要先关闭篡改防护；Windows 可能会自行恢复。可逆。", es: "Escribe las directivas y pide a Defender que desactive la protección en tiempo real. Requiere tener la Protección contra manipulaciones desactivada; Windows puede restaurarla por sí solo. Reversible.", de: "Schreibt die Richtlinien und bittet Defender, den Echtzeitschutz auszuschalten. Erfordert ausgeschalteten Manipulationsschutz; Windows kann ihn selbst wiederherstellen. Umkehrbar.", fr: "Écrit les stratégies et demande à Defender de désactiver la protection en temps réel. Nécessite une protection contre les manipulations désactivée ; Windows peut la rétablir de lui-même. Réversible.", tr: "İlkeleri yazar ve Defender'dan gerçek zamanlı korumayı kapatmasını ister. Kurcalama Koruması'nın kapalı olması gerekir; Windows kendi başına geri açabilir. Geri alınabilir.", tw: "寫入原則並要求 Defender 關閉即時防護。需要先關閉竄改防護；Windows 可能會自行恢復。可還原。", uk: "Пише політики та просить Defender вимкнути захист у реальному часі. Потрібна вимкнена захист від підроблення; Windows може повернути захист сама. Оборотно."),
            Id::PauseUpd => t!("Пишет в политику Windows Update «не обновлять автоматически» и окно паузы до 2070 года: центр обновлений перестаёт качать и ставить всё сам. Выключение возвращает как было.", "Writes the Windows Update policy 'do not update automatically' with a pause window until 2070: the update center stops downloading and installing on its own. Turning it off restores everything.", ja: "Windows Update のポリシーに「自動更新しない」と 2070 年までの一時停止期間を書き込み、更新センターが勝手にダウンロードやインストールをしないようにします。オフにすると元に戻ります。", pt: "Grava na política do Windows Update 'não atualizar automaticamente' com uma janela de pausa até 2070: a central de atualizações para de baixar e instalar por conta própria. Desligar restaura tudo.", zh: "向 Windows Update 策略写入“不自动更新”并将暂停窗口设到 2070 年：更新中心不再自动下载和安装。关闭即恢复原状。", es: "Escribe en la directiva de Windows Update 'no actualizar automáticamente' con una ventana de pausa hasta 2070: el centro de actualizaciones deja de descargar e instalar por su cuenta. Desactivarlo lo restaura.", de: "Schreibt in die Windows Update-Richtlinie „nicht automatisch aktualisieren“ mit einem Pausenfenster bis 2070: Das Update-Center lädt und installiert nichts mehr von selbst. Ausschalten stellt alles wieder her.", fr: "Écrit dans la stratégie Windows Update « ne pas mettre à jour automatiquement » avec une fenêtre de pause jusqu’en 2070 : le centre de mise à jour cesse de télécharger et d’installer tout seul. La désactivation restaure tout.", tr: "Windows Update ilkesine 'otomatik güncelleme yazma' değerini ve 2070'e kadar duraklatma penceresini işler: güncelleme merkezi kendi kendine indirme ve kurma yapmaz. Kapatmak eski haline getirir.", tw: "在 Windows Update 原則寫入「不自動更新」並將暫停期間設至 2070 年：更新中心不會再自行下載與安裝。關閉即可還原。", uk: "Пише в політику Windows Update «не оновлювати автоматично» із вікном паузи до 2070 року: центр оновлень перестає сам завантажувати й установлювати. Вимкнення повертає все як було."),
            Id::SvcKill => t!("Выключает службы из встроенного списка: устаревшие помощники (RPC-локатор, ALG, факс, SNMP, MSDTC), оптимизацию доставки, печать и уведомления принтеров, поиск Windows и SysMain, теневые копии (точки восстановления и предыдущие версии перестают работать), виртуальные диски управления дисками и фоновый обновлятор Edge — его процессы закрываются, а папка обновлений удаляется без восстановления (Edge пересоздаст её сам). Выключение возвращает каждую службу как была, часть служб выключится после перезагрузки.", "Turns off the services on its built-in list: legacy helpers (RPC locator, ALG, fax, SNMP, MSDTC), Delivery Optimization, printing and printer notifications, Windows Search and SysMain, shadow copies (restore points and previous versions stop working), Disk Management's virtual disks, and the Edge background updater - its processes are killed and its update folder is deleted without restore (Edge recreates it itself). Turning it off brings every service back as it was; some go down after a reboot.", ja: "組み込みリストのサービスを無効化します: 旧式のヘルパー (RPC ロケーター、ALG、FAX、SNMP、MSDTC)、配信の最適化、印刷とプリンター通知、Windows Search と SysMain、シャドウ コピー (復元ポイントと以前のバージョンが使えなくなります)、ディスクの管理の仮想ディスク、Edge のバックグラウンド アップデーター (プロセスを停止し、更新フォルダーは復元せず削除します。Edge が自分で再作成します)。オフにすると各サービスは元どおりに戻ります。一部は再起動後に停止します。", pt: "Desativa os serviços da sua lista embutida: auxiliares antigos (localizador RPC, ALG, fax, SNMP, MSDTC), Otimização de Entrega, impressão e notificações de impressoras, Windows Search e SysMain, cópias de sombra (pontos de restauração e versões anteriores param de funcionar), discos virtuais do Gerenciamento de Discos e o atualizador em segundo plano do Edge - os processos são mortos e a pasta de atualizações é apagada sem restauração (o Edge a recria sozinho). Desligar devolve cada serviço como estava; alguns caem após reiniciar.", zh: "关闭内置清单上的服务：旧式辅助服务（RPC 定位器、ALG、传真、SNMP、MSDTC）、传递优化、打印与打印机通知、Windows 搜索和 SysMain、卷影复制（还原点和以前的版本将失效）、磁盘管理的虚拟磁盘，以及 Edge 后台更新程序——其进程会被结束，更新文件夹被删除且不还原（Edge 会自行重建）。关闭时每项服务都会恢复原状；部分服务在重启后才停止。", es: "Desactiva los servicios de su lista integrada: ayudantes antiguos (localizador RPC, ALG, fax, SNMP, MSDTC), Optimización de distribución, impresión y notificaciones de impresoras, Windows Search y SysMain, copias sombra (los puntos de restauración y versiones anteriores dejan de funcionar), discos virtuales de la Administración de discos y el actualizador en segundo plano de Edge - se cierran sus procesos y su carpeta de actualizaciones se borra sin restaurar (Edge la vuelve a crear sola). Al desactivarlo cada servicio vuelve como estaba; algunos se detienen tras reiniciar.", de: "Schaltet die Dienste der eingebauten Liste aus: veraltete Helfer (RPC-Locator, ALG, Fax, SNMP, MSDTC), Übermittlungsoptimierung, Drucken und Druckerbenachrichtigungen, Windows-Suche und SysMain, Schattenkopien (Wiederherstellungspunkte und frühere Versionen fallen aus), virtuelle Datenträger der Datenträgerverwaltung und den Edge-Hintergrund-Updater - seine Prozesse werden beendet, sein Update-Ordner ohne Wiederherstellung gelöscht (Edge erstellt ihn selbst neu). Beim Ausschalten kommt jeder Dienst zurück wie er war; manche erst nach einem Neustart.", fr: "Désactive les services de sa liste intégrée : anciens auxiliaires (localisateur RPC, ALG, télécopie, SNMP, MSDTC), optimisation de la distribution, impression et notifications d'imprimantes, Windows Search et SysMain, clichés instantanés (les points de restauration et versions précédentes cessent de fonctionner), disques virtuels de la Gestion des disques et le programme de mise à jour Edge en arrière-plan - ses processus sont tués et son dossier de mises à jour supprimé sans restauration (Edge le recrée lui-même). La désactivation remet chaque service comme avant ; certains ne s'arrêtent qu'après un redémarrage.", tr: "Yerleşik listesindeki hizmetleri kapatır: eski yardımcılar (RPC Bulucu, ALG, Faks, SNMP, MSDTC), Teslimat İyileştirmesi, yazdırma ve yazıcı bildirimleri, Windows Search ve SysMain, gölge kopyalar (kurtarma noktaları ve önceki sürümler çalışmaz), Disk Yönetimi'nin sanal diskleri ve Edge arka plan güncelleyicisi - işlemleri öldürülür ve güncelleme klasörü geri yüklenmeden silinir (Edge kendisi yeniden oluşturur). Kapatmak her hizmeti eski haline getirir; bazıları yeniden başlatmadan sonra durur.", tw: "關閉內建清單上的服務：舊式輔助服務（RPC 定位器、ALG、傳真、SNMP、MSDTC）、傳遞最佳化、列印與印表機通知、Windows 搜尋與 SysMain、磁碟區陰影複製（還原點與以前的版本將失效）、磁碟管理的虛擬磁碟，以及 Edge 背景更新程式——其處理程序會被結束，更新資料夾被刪除且不還原（Edge 會自行重建）。關閉時每項服務都會恢復原狀；部分服務在重新開機後才停止。", uk: "Вимикає служби зі вбудованого списку: застарілі помічники (RPC-локатор, ALG, факс, SNMP, MSDTC), оптимізацію доставки, друк і повідомлення принтерів, пошук Windows і SysMain, тіньові копії (точки відновлення й попередні версії перестають працювати), віртуальні диски керування дисками та фоновий оновлювач Edge — його процеси закриваються, а теку оновлень видалено без відновлення (Edge створить її сам). Вимкнення повертає кожну службу як була; частина служб вимкнеться після перезавантаження."),
            Id::Hibernate => t!("Включает спящий режим и быстрый запуск, физическая кнопка питания переводит в спящий режим, на рабочем столе появляется ярлык «Спящий режим» (Ctrl+Alt+H). Выключение возвращает прежние значения и удаляет ярлык. Спящий режим резервирует hiberfil.sys примерно в 40% объёма ОЗУ.", "Hibernation and fast startup go on, the physical power button hibernates, and a 'Hibernate' shortcut (Ctrl+Alt+H) appears on the desktop. Turning it off restores the previous values and removes the shortcut. Hibernation reserves a hiberfil.sys of about 40% of your RAM.", ja: "休眠と高速スタートアップを有効にし、物理的な電源ボタンで休眠し、デスクトップに「休眠」ショートカット (Ctrl+Alt+H) が現れます。オフにすると以前の値に戻り、ショートカットを削除します。休眠は RAM の約 40% の hiberfil.sys を確保します。", pt: "A hibernação e a inicialização rápida ligam, o botão físico de energia hiberna e um atalho 'Hibernar' (Ctrl+Alt+H) aparece na área de trabalho. Desligar restaura os valores anteriores e remove o atalho. A hibernação reserva um hiberfil.sys de cerca de 40% da RAM.", zh: "开启休眠和快速启动，物理电源按钮改为休眠，桌面上出现“休眠”快捷方式（Ctrl+Alt+H）。关闭时恢复原先的值并删除快捷方式。休眠会预留约内存 40% 大小的 hiberfil.sys。", es: "La hibernación y el inicio rápido se activan, el botón físico de encendido hiberna y un acceso directo 'Hibernar' (Ctrl+Alt+H) aparece en el escritorio. Desactivarlo restaura los valores anteriores y quita el acceso directo. La hibernación reserva un hiberfil.sys de alrededor del 40% de la RAM.", de: "Ruhezustand und Schnellstart gehen an, der physische Netzschalter ruht, und eine „Ruhezustand“-Verknüpfung (Strg+Alt+H) erscheint auf dem Desktop. Ausschalten stellt die alten Werte wieder her und entfernt die Verknüpfung. Der Ruhezustand reserviert eine hiberfil.sys von rund 40 % des RAM.", fr: "La veille prolongée et le démarrage rapide s'activent, le bouton d'alimentation physique met en veille prolongée, et un raccourci « Veille prolongée » (Ctrl+Alt+H) apparaît sur le bureau. La désactivation restaure les valeurs précédentes et supprime le raccourci. La veille prolongée réserve un hiberfil.sys d'environ 40 % de la RAM.", tr: "Hazırda bekleme ve hızlı başlangıç açılır, fiziksel güç düğmesi hazırda bekletir ve masaüstünde bir 'Hazırda Beklet' kısayolu (Ctrl+Alt+H) görünür. Kapatmak önceki değerleri geri getirir ve kısayolu kaldırır. Hazırda bekleme, RAM'in yaklaşık %40'ı kadar bir hiberfil.sys ayırır.", tw: "開啟休眠與快速啟動，實體電源按鈕改為休眠，桌面上出現「休眠」捷徑 (Ctrl+Alt+H)。關閉時恢復原先的值並移除捷徑。休眠會預留約記憶體 40% 大小的 hiberfil.sys。", uk: "Увімкне сплячий режим і швидкий запуск, фізична кнопка живлення переводить у сплячий режим, на робочому столі з'являється ярлик «Сплячий режим» (Ctrl+Alt+H). Вимкнення повертає попередні значення й видаляє ярлик. Сплячий режим резервує hiberfil.sys приблизно у 40% об'єму ОЗП."),
            Id::Watermark => t!("Убирает надпись «Активируйте Windows»: рабочий стол перестаёт её рисовать, уведомления об активации приглушены, две службы лицензирования и их четыре задачи перезапуска отключены. Лицензии Store и Office могут возражать (у скрипта автора тот же эффект); выключение возвращает всё. Надпись исчезнет после следующего выхода из системы или перезагрузки.", "Removes the 'Activate Windows' watermark: the desktop stops painting it, activation notifications are muted, and the two licensing services with their four restart tasks are disabled. Store and Office licensing may object (the author's own script had the same effect); turning it off restores everything. The text disappears after the next sign-out or reboot.", ja: "「Windows のライセンス認証」の文字を消します: デスクトップは描画をやめ、ライセンス認証の通知は沈黙し、2 つのライセンス サービスとその 4 つの再起動タスクが無効になります。Store や Office のライセンスが異議を唱えることがあります (作者のスクリプトと同じ効果です)。オフにするとすべて元に戻ります。文字は次のサインアウトまたは再起動後に消えます。", pt: "Remove o texto 'Ativar Windows': a área de trabalho para de desenhá-lo, as notificações de ativação são silenciadas e os dois serviços de licenciamento com suas quatro tarefas de reinício são desativados. As licenças da Store e do Office podem reclamar (o script do autor tinha o mesmo efeito); desligar restaura tudo. O texto desaparece após a próxima saída ou reinicialização.", zh: "去掉“激活 Windows”水印：桌面不再绘制它，激活通知被静音，两个许可服务及其四个重启任务被停用。Store 和 Office 的许可可能会有异议（作者自己的脚本也是同样效果）；关闭时全部还原。字样会在下次注销或重启后消失。", es: "Elimina el texto 'Activar Windows': el escritorio deja de dibujarlo, las notificaciones de activación se silencian y los dos servicios de licencias con sus cuatro tareas de reinicio se desactivan. Las licencias de Store y Office pueden objetar (el script del autor tenía el mismo efecto); desactivarlo restaura todo. El texto desaparece tras el próximo inicio de sesión o reinicio.", de: "Entfernt das „Windows aktivieren“-Wasserzeichen: Der Desktop hört auf, es zu zeichnen, Aktivierungsbenachrichtigungen verstummen, und die zwei Lizenzdienste mit ihren vier Neustart-Aufgaben werden deaktiviert. Store- und Office-Lizenzierung kann widersprechen (das Skript des Autors hatte denselben Effekt); Ausschalten stellt alles wieder her. Der Text verschwindet nach der nächsten Abmeldung oder einem Neustart.", fr: "Supprime le texte « Activer Windows » : le bureau cesse de le dessiner, les notifications d'activation sont étouffées et les deux services de licence avec leurs quatre tâches de redémarrage sont désactivés. Les licences Store et Office peuvent protester (le script de l'auteur avait le même effet) ; la désactivation restaure tout. Le texte disparaît après la prochaine déconnexion ou un redémarrage.", tr: "'Windows'u Etkinleştir' filigranını kaldırır: masaüstü onu çizmeyi bırakır, etkinleştirme bildirimleri susturulur ve iki lisans hizmeti ile dört yeniden başlatma görevi devre dışı bırakılır. Store ve Office lisansları itiraz edebilir (yazarın kendi betiği de aynı etkiye sahipti); kapatmak her şeyi geri getirir. Yazı bir sonraki oturum kapatmada veya yeniden başlatmada kaybolur.", tw: "移除「啟用 Windows」浮水印：桌面不再繪製它，啟用通知被靜音，兩個授權服務及其四個重新啟動工作被停用。Store 和 Office 的授權可能會有異議（作者自己的腳本也是同樣效果）；關閉時全部還原。字樣會在下次登出或重新開機後消失。", uk: "Прибирає напис «Активуйте Windows»: робочий стіл перестає її малювати, повідомлення про активацію приглушено, дві служби ліцензування та їхні чотири завдання перезапуску вимкнено. Ліцензії Store й Office можуть заперечувати (скрипт автора мав той самий ефект); вимкнення повертає все. Напис зникне після наступного виходу з системи або перезавантаження."),
        }
    }
    fn debloat_group(self) -> Option<&'static str> {
        matches!(self, Id::Updaters | Id::Defender | Id::Ntfs | Id::Dns | Id::Background | Id::Vbs | Id::SvcKill | Id::Hibernate | Id::Watermark).then(|| self.key())
    }
}

#[derive(Clone, PartialEq, Debug)]
pub enum State {
    On,
    AlreadySet, // всё уже так настроено, но не нами: файла отмены нет, выключать нечего
    Off,
    Busy,
    Info(String),        // разовое действие: что сейчас
    Unavailable(String), // почему нельзя
}

static BUSY: Mutex<Vec<Id>> = Mutex::new(vec![]);
static DONE: Mutex<Vec<String>> = Mutex::new(vec![]);

pub fn take_done() -> Vec<String> {
    std::mem::take(&mut *DONE.lock().unwrap())
}

fn program_files() -> PathBuf {
    PathBuf::from(std::env::var_os("ProgramFiles").unwrap_or_else(|| r"C:\Program Files".into()))
}

fn program_data() -> PathBuf {
    PathBuf::from(std::env::var_os("ProgramData").unwrap_or_else(|| r"C:\ProgramData".into()))
}

const WU_AU: &str = r"HKLM\SOFTWARE\Policies\Microsoft\Windows\WindowsUpdate\AU";
const WU_UX: &str = r"HKLM\SOFTWARE\Policies\Microsoft\Windows\WindowsUpdate\UX\Settings";
const DEFENDER_KEY: &str = r"HKLM\SOFTWARE\Policies\Microsoft\Windows Defender";
const SPP_ACTIVATION: &str = r"HKLM\SOFTWARE\Microsoft\Windows NT\CurrentVersion\SoftwareProtectionPlatform\Activation";

/// The marker the "Fast file transferring" switch writes: rust-explorer reads the same file.
fn fastcopy_file() -> PathBuf {
    program_data().join("winrust-fastcopy.txt")
}

fn temp_dirs() -> Vec<PathBuf> {
    let mut v = vec![std::env::temp_dir()];
    let root = std::env::var_os("SystemRoot").map(PathBuf::from).unwrap_or_else(|| PathBuf::from(r"C:\Windows"));
    v.push(root.join("Temp"));
    v
}

/// Total bytes in the temp folders, cached for 30 s: `state` runs every tick and a temp folder can
/// hold tens of thousands of entries.
fn temp_size() -> u64 {
    use std::time::{Duration, Instant};
    static CACHE: Mutex<Option<(Instant, u64)>> = Mutex::new(None);
    let mut c = CACHE.lock().unwrap();
    if let Some((at, v)) = &*c {
        if at.elapsed() < Duration::from_secs(30) { return *v; }
    }
    fn walk(p: &Path, total: &mut u64) {
        for e in fs::read_dir(p).into_iter().flatten().flatten() {
            let path = e.path();
            let Ok(md) = e.metadata() else { continue };
            if md.is_dir() { walk(&path, total); } else { *total += md.len(); }
        }
    }
    let mut total = 0u64;
    for d in temp_dirs() { walk(&d, &mut total); }
    *c = Some((Instant::now(), total));
    total
}

/// The temp cleaner: everything from %TEMP% and Windows\Temp, no Recycle Bin. Files held by running
/// programs (and anything that refuses for another reason) stay; the result says how much went away.
fn clean_temps() -> Result<String, String> {
    fn dir_size(p: &Path) -> u64 {
        fn walk(p: &Path, total: &mut u64) {
            for e in fs::read_dir(p).into_iter().flatten().flatten() {
                let path = e.path();
                if let Ok(md) = e.metadata() {
                    if md.is_dir() { walk(&path, total); } else { *total += md.len(); }
                }
            }
        }
        let mut total = 0u64;
        walk(p, &mut total);
        total
    }
    let (mut freed, mut left) = (0u64, 0u64);
    for d in temp_dirs() {
        for e in fs::read_dir(&d).into_iter().flatten().flatten() {
            let path = e.path();
            let Ok(md) = e.metadata() else { left += 1; continue };
            let size = if md.is_dir() { dir_size(&path) } else { md.len() };
            let ok = if md.is_dir() { fs::remove_dir_all(&path).is_ok() } else { fs::remove_file(&path).is_ok() };
            if ok { freed += size; } else { left += 1; }
        }
    }
    Ok(if left > 0 {
        tf!("освобождено {}, файлов занято и оставлено: {}", "{} freed, {} files were in use and stay", ja: "{} 解放、使用中で残ったファイル: {}", pt: "{} liberados, arquivos em uso que ficaram: {}", zh: "已释放 {}，被占用而保留的文件：{}", es: "{} liberados, archivos en uso que se quedan: {}", de: "{} freigegeben, im Zugriff und geblieben: {}", fr: "{} libérés, fichiers en cours d’utilisation et conservés : {}", tr: "{} boşaltıldı, kullanımda olup kalan dosya: {}", tw: "已釋放 {}，因使用中而保留的檔案：{}", uk: "звільнено {}, файлів зайнято й залишено: {}", crate::ui::fmt_mem(freed), left)
    } else {
        tf!("освобождено {}", "{} freed", ja: "{} 解放", pt: "{} liberados", zh: "已释放 {}", es: "{} liberados", de: "{} freigegeben", fr: "{} libérés", tr: "{} boşaltıldı", tw: "已釋放 {}", uk: "звільнено {}", crate::ui::fmt_mem(freed))
    })
}

/// The pause-until-2070 switch: the Windows Update policy stops automatic updates, and the Settings
/// app's own pause window runs to 2070, so nothing turns itself back on after a while.
fn pause_updates(on: bool) -> Result<String, String> {
    if on {
        let starts = ["PauseFeatureUpdatesStartTime", "PauseQualityUpdatesStartTime", "PauseUpdatesStartTime"];
        let ends = ["PauseFeatureUpdatesEndTime", "PauseQualityUpdatesEndTime", "PauseUpdatesExpiryTime"];
        let ok = winrust_common::reg::set_dword(WU_AU, "NoAutoUpdate", 1)
            && starts.iter().all(|n| winrust_common::reg::set_text(WU_UX, n, "2010-01-01T00:00:00Z"))
            && ends.iter().all(|n| winrust_common::reg::set_text(WU_UX, n, "2070-01-01T00:00:00Z"));
        if ok {
            Ok(t!("включено: обновления не ставятся сами до 2070 года", "on: nothing installs itself until 2070", ja: "オン: 2070 年まで自動ではインストールされません", pt: "ligado: nada se instala sozinho até 2070", zh: "开：2070 年前不会自动安装更新", es: "activado: nada se instala por su cuenta hasta 2070", de: "an: bis 2070 installiert sich nichts von selbst", fr: "activé : rien ne s’installe tout seul jusqu’en 2070", tr: "açık: 2070'e kadar kendi kendine kurulum olmaz", tw: "開啟：2070 年前不會自動安裝更新", uk: "увімкнено: оновлення не встановлюються самі до 2070 року").into())
        } else {
            Err(t!("политика не записалась", "the policy was not written", ja: "ポリシーを書き込めませんでした", pt: "a política não foi gravada", zh: "策略未能写入", es: "no se pudo escribir la directiva", de: "die Richtlinie wurde nicht geschrieben", fr: "la stratégie n’a pas été écrite", tr: "ilke yazılamadı", tw: "原則未能寫入", uk: "політику не записано").into())
        }
    } else {
        let _ = winrust_common::reg::delete_value(WU_AU, "NoAutoUpdate");
        for n in ["PauseFeatureUpdatesStartTime", "PauseFeatureUpdatesEndTime", "PauseQualityUpdatesStartTime", "PauseQualityUpdatesEndTime", "PauseUpdatesStartTime", "PauseUpdatesExpiryTime"] {
            let _ = winrust_common::reg::delete_value(WU_UX, n);
        }
        Ok(t!("возвращено как было", "restored", ja: "復元しました", pt: "restaurado", zh: "已恢复", es: "restaurado", de: "wiederhergestellt", fr: "restauré", tr: "geri yüklendi", tw: "已還原", uk: "повернуто як було").into())
    }
}

/// Defender off: the policies first (they persist), then PowerShell for the real-time switch, which
/// Tamper Protection may refuse — the error is reported as it is.
fn defender_off(on: bool) -> Result<String, String> {
    let ps = if on { "Set-MpPreference -DisableRealtimeMonitoring $true" } else { "Set-MpPreference -DisableRealtimeMonitoring $false" };
    let out = Command::new("powershell").args(["-NoProfile", "-NonInteractive", "-Command", ps]).creation_flags(0x0800_0000).output().map_err(|e| e.to_string())?;
    let shell_ok = out.status.success();
    if on {
        let ok = winrust_common::reg::set_dword(DEFENDER_KEY, "DisableAntiSpyware", 1)
            && winrust_common::reg::set_dword(DEFENDER_KEY, "DisableAntiVirus", 1);
        if shell_ok && ok {
            Ok(t!("выключено: защита в реальном времени не работает (Tamper Protection может вернуть её)", "off: real-time protection is down (Tamper Protection may restore it)", ja: "オフ: リアルタイム保護は停止しました (改ざん防止が戻すことがあります)", pt: "desativado: a proteção em tempo real está desligada (a Proteção contra Adulteração pode restaurá-la)", zh: "关：实时防护已关闭（篡改防护可能会恢复它）", es: "desactivado: la protección en tiempo real está fuera (la Protección contra manipulaciones puede restaurarla)", de: "aus: der Echtzeitschutz ist aus (der Manipulationsschutz kann ihn wiederherstellen)", fr: "désactivé : la protection en temps réel est hors service (la protection contre les manipulations peut la rétablir)", tr: "kapalı: gerçek zamanlı koruma devre dışı (Kurcalama Koruması geri açabilir)", tw: "關閉：即時防護已停用（竄改防護可能會恢復）", uk: "вимкнено: захист у реальному часі не працює (захист від підроблення може його повернути)").into())
        } else if !shell_ok {
            let err = String::from_utf8_lossy(&out.stderr);
            Err(err.lines().last().unwrap_or("powershell").to_string())
        } else {
            Err(t!("политики не записались", "the policies were not written", ja: "ポリシーを書き込めませんでした", pt: "as políticas não foram gravadas", zh: "策略未能写入", es: "no se pudieron escribir las directivas", de: "die Richtlinien wurden nicht geschrieben", fr: "les stratégies n’ont pas été écrites", tr: "ilkeler yazılamadı", tw: "原則未能寫入", uk: "політики не записано").into())
        }
    } else {
        let _ = winrust_common::reg::delete_value(DEFENDER_KEY, "DisableAntiSpyware");
        let _ = winrust_common::reg::delete_value(DEFENDER_KEY, "DisableAntiVirus");
        if shell_ok {
            Ok(t!("защита включена обратно", "protection is back on", ja: "保護を再度有効にしました", pt: "a proteção voltou a ficar ativa", zh: "防护已重新开启", es: "la protección está activa de nuevo", de: "der Schutz ist wieder an", fr: "la protection est réactivée", tr: "koruma yeniden açık", tw: "防護已重新開啟", uk: "захист увімкнено назад").into())
        } else {
            let err = String::from_utf8_lossy(&out.stderr);
            Err(err.lines().last().unwrap_or("powershell").to_string())
        }
    }
}

fn topbar_installed() -> bool {
    program_files().join(r"topbar\topbar.exe").is_file()
}

/// debloat.exe: установленный плагин или копия рядом с диспетчером (её кладёт установщик).
fn debloat_exe() -> Option<PathBuf> {
    let near = std::env::current_exe().ok().and_then(|e| Some(e.parent()?.join("debloat.exe")));
    [Some(program_files().join(r"debloat\debloat.exe")), near].into_iter().flatten().find(|p| p.is_file())
}

fn debloat_applied(group: &str) -> bool {
    program_data().join("winrust-debloat").join(format!("undo-{group}.txt")).is_file()
}

/// The debloat state the undo files do not know about: a reinstall leaves the Windows side as it was
/// while the files are gone, and the row then read as Off while the system was still set (patch 1).
/// Each group answers from its own artifacts on the system — cheap reads only: `state` runs every tick.
fn applied_without_file(g: &str) -> bool {
    match g {
        "dns" => hosts_marked(),
        "updaters" => UPD_SERVICES.iter().any(|s| winrust_common::svc::start_mode(s) == Some("disabled")),
        "defender" => a_defender_exclusion(),
        "services" => kill_core_disabled(),
        "hibernate" => hibernate_shortcut_exists(),
        "watermark" => winrust_common::reg::get_dword(SPP_ACTIVATION, "NotificationDisabled") == Some(1),
        _ => false,
    }
}

/// Five of the services the kill list turns off are on by default, so three of them sitting
/// disabled is a choice somebody made (the author's own script, another tool) — not our file.
const KILL_CORE: [&str; 5] = ["Spooler", "WSearch", "SysMain", "DoSvc", "VSS"];

fn kill_core_disabled() -> bool {
    KILL_CORE.iter().filter(|s| winrust_common::svc::start_mode(s) == Some("disabled")).count() >= 3
}

/// The Hibernate.lnk the hibernate group creates: its presence says the group was set, whoever did it.
fn hibernate_shortcut_exists() -> bool {
    use windows_sys::Win32::{System::Com::CoTaskMemFree, UI::Shell::{FOLDERID_Desktop, SHGetKnownFolderPath}};
    let mut p: *mut u16 = null_mut();
    if unsafe { SHGetKnownFolderPath(&FOLDERID_Desktop, 0, std::ptr::null_mut(), &mut p) } != 0 || p.is_null() {
        return false;
    }
    let n = unsafe { (0..).take_while(|&i| *p.add(i) != 0).count() };
    let s = String::from_utf16_lossy(unsafe { std::slice::from_raw_parts(p, n) });
    unsafe { CoTaskMemFree(p as *mut _) };
    PathBuf::from(s).join("Hibernate.lnk").is_file()
}

/// The updater services debloat turns off (the list lives in debloat's own source); one of them
/// sitting disabled says the group is set, whoever did it.
const UPD_SERVICES: [&str; 9] = ["AdobeARMservice", "AdobeUpdateService", "AGSService", "AGMService", "MozillaMaintenance", "dbupdate", "dbupdatem", "ccleaner", "ccleanerm"];

/// debloat marks its hosts block with two comment lines; the opening one is proof enough.
fn hosts_marked() -> bool {
    let root = std::env::var("SystemRoot").unwrap_or_else(|_| r"C:\Windows".into());
    std::fs::read(PathBuf::from(root).join(r"System32\drivers\etc\hosts")).map(|b| has_hosts_marker(&b)).unwrap_or(false)
}

/// Pure so the marker search is testable without Windows.
fn has_hosts_marker(bytes: &[u8]) -> bool {
    let m = b"# >>> WinRust DNS block >>>";
    bytes.windows(m.len()).any(|w| w == m)
}

/// Defender exclusions live in the registry with the path as the value's name: one of our build
/// cache folders present there says the group is set (Get-MpPreference would ask PowerShell on
/// every tick — the registry read is what the exclusions are behind).
fn a_defender_exclusion() -> bool {
    let key = &winrust_common::reg::user_path(r"HKLM\SOFTWARE\Microsoft\Windows Defender\Exclusions\Paths");
    let Some(home) = std::env::var_os("USERPROFILE") else { return false };
    for d in [".cargo", ".rustup", r".nuget\packages"] {
        let p = PathBuf::from(&home).join(d);
        if p.is_dir() && winrust_common::reg::exists(key, Some(&p.display().to_string())) {
            return true;
        }
    }
    false
}

/// The J9 honesty probe: the row's On/Off says what is CONFIGURED (the registry the group writes), but
/// VBS itself turns over only at the next boot. The running state comes from Win32_DeviceGuard once per
/// process (it cannot change while we run), through PowerShell's CIM reader like Windows' own checks.
const HVCI_STATE_KEY: &str = r"HKLM\SYSTEM\CurrentControlSet\Control\DeviceGuard\Scenarios\HypervisorEnforcedCodeIntegrity";

/// VBS/HVCI actually running now: `SecurityServicesRunning` contains the HVCI service code 2. None while
/// the background probe has not landed (or when WMI refuses) — the row then stays without the note.
pub fn vbs_running() -> Option<bool> {
    static STATE: std::sync::OnceLock<Option<bool>> = std::sync::OnceLock::new();
    static PROBING: std::sync::atomic::AtomicBool = std::sync::atomic::AtomicBool::new(false);
    if let Some(v) = STATE.get() {
        return *v;
    }
    if !PROBING.swap(true, std::sync::atomic::Ordering::SeqCst) {
        std::thread::spawn(|| {
            let v = vbs_running_probe();
            let _ = STATE.set(v);
            PROBING.store(false, std::sync::atomic::Ordering::SeqCst);
        });
    }
    None
}

fn vbs_running_probe() -> Option<bool> {
    let out = Command::new("powershell")
        .args(["-NoProfile", "-Command", "(Get-CimInstance -Namespace root/Microsoft/Windows/DeviceGuard -ClassName Win32_DeviceGuard).SecurityServicesRunning"])
        .creation_flags(0x0800_0000 /* CREATE_NO_WINDOW */)
        .output()
        .ok()?;
    out.status.success().then(|| {
        let s = String::from_utf8_lossy(&out.stdout);
        s.split_whitespace().any(|t| t == "2")
    })
}

/// Whether the configured state and the running state disagree — the note under the row when the switch
/// cannot have taken effect yet (or still holds the old state) until the reboot. Pure, so it is pinned.
pub fn vbs_restart_note(configured_on: bool, running_on: bool) -> Option<String> {
    (configured_on != running_on).then(|| if running_on {
        t!("работает до перезагрузки", "still runs until the reboot", ja: "再起動まで動作", pt: "funciona até reiniciar", zh: "重启前仍在运行", es: "sigue hasta el reinicio", de: "läuft bis zum Neustart", fr: "actif jusqu’au redémarrage", tr: "yeniden başlatmaya kadar çalışır", tw: "重開機前仍在運作", uk: "працює до перезавантаження").into()
    } else {
        t!("вступит в силу после перезагрузки", "takes effect after the reboot", ja: "再起動後に有効", pt: "entra em vigor após reiniciar", zh: "重启后生效", es: "surte efecto tras reiniciar", de: "wird nach dem Neustart wirksam", fr: "prendra effet au redémarrage", tr: "yeniden başlatmadan sonra etkin", tw: "重開機後生效", uk: "набуде чинності після перезавантаження").into()
    })
}

/// The note for the row's own state: memory integrity is configured on when its `Enabled` is 1 (missing
/// means off, like Windows' own page reads it).
pub fn vbs_note() -> Option<String> {
    let configured_on = winrust_common::reg::get_dword(HVCI_STATE_KEY, "Enabled") == Some(1);
    vbs_running().and_then(|run| vbs_restart_note(configured_on, run))
}

pub fn state(id: Id, is_admin: bool) -> State {
    if BUSY.lock().unwrap().contains(&id) {
        return State::Busy;
    }
    if !is_admin {
        return State::Unavailable(t!("нужен администратор", "administrator needed", ja: "管理者権限が必要です", pt: "requer administrador", zh: "需要管理员权限", es: "se necesita administrador", de: "Administrator erforderlich", fr: "droits d’administrateur requis", tr: "yönetici izni gerekiyor", tw: "需要系統管理員權限", uk: "потрібен адміністратор").into());
    }
    let on = |b: bool| if b { State::On } else { State::Off };
    match id {
        Id::Game | Id::Work => on(active_profile() == Some(id)),
        Id::MemNow => match winrust_common::mem::lists() {
            Some(l) => State::Info(tf!("свободно {}, кэш {}", "free {}, cache {}", ja: "空き {}、キャッシュ {}", pt: "livre {}, cache {}", zh: "可用 {}，缓存 {}", es: "libre {}, caché {}", de: "frei {}, Cache {}", fr: "libre {}, cache {}", tr: "boş {}, önbellek {}", tw: "可用 {}，快取 {}", uk: "вільно {}, кеш {}", crate::ui::fmt_mem(l.free), crate::ui::fmt_mem(l.standby))),
            None => State::Unavailable(t!("нет права SeProfileSingleProcess", "no SeProfileSingleProcess right", ja: "SeProfileSingleProcess 権限がありません", pt: "sem o direito SeProfileSingleProcess", zh: "缺少 SeProfileSingleProcess 权限", es: "falta el privilegio SeProfileSingleProcess", de: "Recht SeProfileSingleProcess fehlt", fr: "droit SeProfileSingleProcess manquant", tr: "SeProfileSingleProcess yetkisi yok", tw: "缺少 SeProfileSingleProcess 權限", uk: "немає права SeProfileSingleProcess").into()),
        },
        Id::MemAuto if !topbar_installed() => State::Unavailable(t!("нужна панель topbar", "needs the topbar", ja: "topbar が必要です", pt: "requer a topbar", zh: "需要 topbar", es: "necesita la topbar", de: "erfordert topbar", fr: "nécessite la topbar", tr: "topbar gerekiyor", tw: "需要 topbar", uk: "потрібна панель topbar").into()),
        Id::MemAuto => on(winrust_common::mem::auto_on()),
        Id::TempNow => State::Info(tf!("во временных папках {}", "temp folders hold {}", ja: "テンポラリに {}", pt: "as pastas temporárias têm {}", zh: "临时文件夹共 {}", es: "las carpetas temporales ocupan {}", de: "in den Temp-Ordnern liegen {}", fr: "les dossiers temporaires occupent {}", tr: "geçici klasörlerde {} var", tw: "暫存資料夾共 {}", uk: "у тимчасових теках {}", crate::ui::fmt_mem(temp_size()))),
        Id::FastCopy => on(fastcopy_file().is_file()),
        Id::DefenderOff => on(winrust_common::reg::get_dword(DEFENDER_KEY, "DisableAntiSpyware") == Some(1)),
        Id::PauseUpd => on(winrust_common::reg::get_dword(WU_AU, "NoAutoUpdate") == Some(1)),
        Id::Shell if !topbar_installed() => State::Unavailable(t!("нужна панель topbar (без неё не будет меню «Пуск»)", "needs the topbar (no Start menu without it)", ja: "topbar が必要です (なければスタート メニューがありません)", pt: "requer a topbar (sem ela não há menu Iniciar)", zh: "需要 topbar（没有它就没有开始菜单）", es: "necesita la topbar (sin ella no hay menú Inicio)", de: "erfordert topbar (ohne sie gibt es kein Startmenü)", fr: "nécessite la topbar (sans elle, le menu Démarrer est indisponible)", tr: "topbar gerekiyor (onsuz Başlat menüsü yok)", tw: "需要 topbar（否則將沒有開始功能表）", uk: "потрібна панель topbar (без неї не буде меню «Пуск»)").into()),
        Id::Shell => on(shell_blocked()),
        // still "on" while an undo file exists, so that it can be turned off
        Id::Defender if !debloat_applied("defender") && !winrust_common::svc::exists("WinDefend") => State::Unavailable(t!("Microsoft Defender не установлен", "Microsoft Defender is not installed", ja: "Microsoft Defender がインストールされていません", pt: "o Microsoft Defender não está instalado", zh: "未安装 Microsoft Defender", es: "Microsoft Defender no está instalado", de: "Microsoft Defender ist nicht installiert", fr: "Microsoft Defender n’est pas installé", tr: "Microsoft Defender yüklü değil", tw: "未安裝 Microsoft Defender", uk: "Microsoft Defender не встановлено").into()),
        _ => match (id.debloat_group(), debloat_exe()) {
            (Some(g), Some(_)) if !debloat_applied(g) && (winrust_common::tweaks::already_set(g) || applied_without_file(g)) => State::AlreadySet,
            (Some(g), Some(_)) => on(debloat_applied(g)),
            _ => State::Unavailable(t!("нет debloat.exe (переустановите диспетчер задач)", "no debloat.exe (reinstall the task manager)", ja: "debloat.exe がありません (タスク マネージャーを再インストールしてください)", pt: "sem debloat.exe (reinstale o gerenciador de tarefas)", zh: "找不到 debloat.exe（请重新安装任务管理器）", es: "falta debloat.exe (reinstala el administrador de tareas)", de: "debloat.exe fehlt (Task-Manager neu installieren)", fr: "debloat.exe introuvable (réinstallez le Gestionnaire des tâches)", tr: "debloat.exe yok (Görev Yöneticisi'ni yeniden yükle)", tw: "找不到 debloat.exe（請重新安裝工作管理員）", uk: "немає debloat.exe (перевстановіть диспетчер завдань)").into()),
        },
    }
}

/// Запускает включение/выключение в фоне. Err — сразу понятно, что нельзя (текст для подсказки).
pub fn start(id: Id, on: bool, donors: Vec<u32>) -> Result<(), String> {
    match state(id, true) {
        State::Busy => return Err(t!("уже выполняется", "already running", ja: "すでに実行中", pt: "já em execução", zh: "已在运行", es: "ya está en marcha", de: "läuft bereits", fr: "déjà en cours d’exécution", tr: "zaten çalışıyor", tw: "已在執行中", uk: "уже виконується").into()),
        State::Unavailable(why) => return Err(why),
        State::AlreadySet => return Err(t!("уже настроено не здесь: менять и отменять нечего", "already set, but not from here: nothing to change or undo", ja: "ここ以外ですでに設定済みです: 変更や取り消しは不要です", pt: "já definido, mas não por aqui: nada a alterar ou desfazer", zh: "已在别处设置：没有可更改或撤销的内容", es: "ya establecido, pero no desde aquí: nada que cambiar ni deshacer", de: "bereits gesetzt, aber nicht von hier: nichts zu ändern oder rückgängig zu machen", fr: "déjà configuré, mais pas depuis ici : rien à modifier ni à annuler", tr: "zaten ayarlı, ancak buradan değil: değiştirilecek veya geri alınacak bir şey yok", tw: "已在別處設定：沒有可變更或還原的內容", uk: "уже налаштовано не тут: змінювати й скасовувати нічого").into()),
        _ => {}
    }
    if matches!(id, Id::MemNow | Id::TempNow) && !on {
        return Err(t!("это разовое действие: выключать нечего", "a one-time action: nothing to disable", ja: "一度きりの操作です: 無効にするものはありません", pt: "uma ação única: nada a desativar", zh: "一次性操作：没有可禁用的项目", es: "es una acción única: no hay nada que deshabilitar", de: "eine einmalige Aktion: nichts zu deaktivieren", fr: "action ponctuelle : rien à désactiver", tr: "tek seferlik işlem: devre dışı bırakılacak bir şey yok", tw: "一次性動作：無可停用的項目", uk: "це одноразова дія: вимикати нічого").into());
    }
    BUSY.lock().unwrap().push(id);
    std::thread::spawn(move || {
        let r = run(id, on, &donors);
        BUSY.lock().unwrap().retain(|&x| x != id);
        let head = id.title();
        DONE.lock().unwrap().push(match r {
            Ok(msg) => format!("{head}: {msg}"),
            Err(e) => tf!("{head}: ошибка — {e}", "{head}: error - {e}", ja: "{head}: エラー - {e}", pt: "{head}: erro - {e}", zh: "{head}：错误——{e}", es: "{head}: error: {e}", de: "{head}: Fehler - {e}", fr: "{head} : erreur — {e}", tr: "{head}: hata - {e}", tw: "{head}：錯誤——{e}", uk: "{head}: помилка — {e}"),
        });
    });
    Ok(())
}

fn run(id: Id, on: bool, donors: &[u32]) -> Result<String, String> {
    match id {
        Id::Game | Id::Work if on => profile_on(id, donors),
        Id::Game | Id::Work => profile_off(donors),
        Id::MemNow => {
            let before = winrust_common::mem::lists();
            winrust_common::mem::purge_standby().map_err(|st| tf!("NTSTATUS 0x{:08X}", "NTSTATUS 0x{:08X}", ja: "NTSTATUS 0x{:08X}", pt: "NTSTATUS 0x{:08X}", zh: "NTSTATUS 0x{:08X}", fr: "NTSTATUS 0x{ :08X}", tw: "NTSTATUS 0x{:08X}", uk: "NTSTATUS 0x{:08X}", st as u32))?;
            let freed = match (before, winrust_common::mem::lists()) {
                (Some(a), Some(b)) => b.free.saturating_sub(a.free),
                _ => 0,
            };
            Ok(tf!("освобождено {}", "{} freed", ja: "{} 解放", pt: "{} liberados", zh: "已释放 {}", es: "{} liberados", de: "{} freigegeben", fr: "{} libérés", tr: "{} boşaltıldı", tw: "已釋放 {}", uk: "звільнено {}", crate::ui::fmt_mem(freed)))
        }
        Id::MemAuto => {
            let f = winrust_common::mem::auto_file().ok_or("ProgramData?")?;
            if on {
                fs::create_dir_all(f.parent().unwrap()).and_then(|_| fs::write(&f, "1")).map_err(|e| e.to_string())?;
                Ok(t!("включено (работает, пока запущена панель)", "on (works while the bar runs)", ja: "オン (バーの実行中に動作)", pt: "ligado (funciona enquanto a barra estiver em execução)", zh: "开（仅在 topbar 运行时有效）", es: "activado (funciona mientras la barra esté en marcha)", de: "an (wirkt, solange die Leiste läuft)", fr: "activé (fonctionne tant que la barre est active)", tr: "açık (çubuk çalışırken etkili)", tw: "開啟（於 topbar 執行期間生效）", uk: "увімкнено (працює, поки запущена панель)").into())
            } else {
                let _ = fs::remove_file(&f);
                Ok(t!("выключено", "off", ja: "オフ", pt: "desligado", zh: "关", es: "desactivado", de: "aus", fr: "désactivé", tr: "kapalı", tw: "關閉", uk: "вимкнено").into())
            }
        }
        Id::Shell => shell_set(on),
        Id::TempNow => clean_temps(),
        Id::FastCopy => {
            let f = fastcopy_file();
            if on {
                fs::create_dir_all(f.parent().unwrap()).and_then(|_| fs::write(&f, "1")).map_err(|e| e.to_string())?;
                Ok(t!("включено: вставки идут через движок копирования Windows", "on: pastes go through the Windows copy engine", ja: "オン: 貼り付けが Windows のコピーエンジンを使います", pt: "ligado: colagens usam o motor de cópia do Windows", zh: "开：粘贴走 Windows 复制引擎", es: "activado: los pegados usan el motor de copia de Windows", de: "an: Einfügen läuft über die Windows-Kopier-Engine", fr: "activé : les collages passent par le moteur de copie de Windows", tr: "açık: yapıştırmalar Windows kopyalama motorunu kullanır", tw: "開啟：貼上改用 Windows 複製引擎", uk: "увімкнено: вставлення йдуть через рушій копіювання Windows").into())
            } else {
                let _ = fs::remove_file(&f);
                Ok(t!("выключено", "off", ja: "オフ", pt: "desligado", zh: "关", es: "desactivado", de: "aus", fr: "désactivé", tr: "kapalı", tw: "關閉", uk: "вимкнено").into())
            }
        }
        Id::DefenderOff => defender_off(on),
        Id::PauseUpd => pause_updates(on),
        _ => {
            let exe = debloat_exe().ok_or("debloat.exe")?;
            let g = id.debloat_group().unwrap();
            let o = Command::new(&exe).args([if on { "--apply" } else { "--undo" }, g]).creation_flags(0x0800_0000).output().map_err(|e| e.to_string())?;
            if o.status.success() {
                Ok(if on { t!("включено", "on", ja: "オン", pt: "ligado", zh: "开", es: "activado", de: "an", fr: "activé", tr: "açık", tw: "開啟", uk: "увімкнено") } else { t!("возвращено как было", "restored", ja: "復元しました", pt: "restaurado", zh: "已恢复", es: "restaurado", de: "wiederhergestellt", fr: "restauré", tr: "geri yüklendi", tw: "已還原", uk: "повернуто як було") }.into())
            } else {
                let err = String::from_utf8_lossy(&o.stderr);
                Err(err.lines().last().unwrap_or("debloat").to_string())
            }
        }
    }
}

/// Возвращает всё включённое здесь (удаление диспетчера). Синхронно; список ошибок.
pub fn undo_all() -> Vec<String> {
    let mut errs = vec![];
    for id in ALL {
        let applied = match id {
            Id::Game => active_profile().is_some(),
            Id::Work | Id::MemNow | Id::TempNow => false, // один файл профиля на оба; очистка — разовое действие
            Id::MemAuto => winrust_common::mem::auto_on(),
            Id::FastCopy => fastcopy_file().is_file(),
            Id::DefenderOff => winrust_common::reg::get_dword(DEFENDER_KEY, "DisableAntiSpyware") == Some(1),
            Id::PauseUpd => winrust_common::reg::get_dword(WU_AU, "NoAutoUpdate") == Some(1),
            Id::Shell => SHELL_EXES.iter().any(|e| debugger(e).is_some_and(|d| ours(&d))),
            _ => id.debloat_group().is_some_and(debloat_applied),
        };
        if applied {
            if let Err(e) = run(id, false, &[]) {
                errs.push(format!("{}: {e}", id.title()));
            }
        }
    }
    errs
}

// ---------- профили ----------

/// (имя процесса, аргументы для запуска обратно; None — не запускать: помощник или пакетное приложение, оно встанет само)
type ProcSpec = (&'static str, Option<&'static str>);

const GAME_SVCS: &[&str] = &["wuauserv", "BITS", "DoSvc", "UsoSvc", "Spooler", "WSearch", "DiagTrack", "MapsBroker", "WerSvc"];
const GAME_PROCS: &[ProcSpec] = &[
    ("onedrive.exe", Some("/background")),
    ("teams.exe", None),
    ("ms-teams.exe", None),
    ("dropbox.exe", Some("/systemstartup")),
    ("googledrivefs.exe", Some("")),
    ("phoneexperiencehost.exe", None),
    ("widgets.exe", None),
    ("adobecollabsync.exe", None),
    ("creative cloud.exe", None),
];
const WORK_SVCS: &[&str] = &["Steam Client Service", "XblAuthManager", "XblGameSave", "XboxNetApiSvc", "EABackgroundService", "EpicOnlineServices"];
const WORK_PROCS: &[ProcSpec] = &[
    ("steam.exe", Some("-silent")),
    ("steamwebhelper.exe", None),
    ("epicgameslauncher.exe", Some("-silent")),
    ("epicwebhelper.exe", None),
    ("battle.net.exe", Some("")),
    ("eadesktop.exe", Some("")),
    ("upc.exe", Some("")),
    ("galaxyclient.exe", Some("")),
    ("overwolf.exe", None),
    ("xboxpcapp.exe", None),
    ("gamebar.exe", None),
    ("gamebarftserver.exe", None),
];

fn profile_file() -> PathBuf {
    program_data().join(r"WinRust\profile.txt")
}

/// Файл профиля: первая строка game/work, дальше `svc|<имя>` (остановлено нами) и `run|<команда>` (закрыто нами).
pub fn parse_profile(text: &str) -> Option<(Id, Vec<String>, Vec<String>)> {
    let mut lines = text.lines();
    let id = match lines.next()?.trim() {
        "game" => Id::Game,
        "work" => Id::Work,
        _ => return None,
    };
    let (mut svcs, mut runs) = (vec![], vec![]);
    for l in lines {
        if let Some(s) = l.strip_prefix("svc|") {
            svcs.push(s.to_string());
        } else if let Some(r) = l.strip_prefix("run|") {
            runs.push(r.to_string());
        }
    }
    Some((id, svcs, runs))
}

fn profile_text(id: Id, svcs: &[&str], runs: &[String]) -> String {
    let mut text = format!("{}\n", id.key());
    for s in svcs {
        text += &format!("svc|{s}\n");
    }
    for r in runs {
        text += &format!("run|{r}\n");
    }
    text
}

/// profile.txt лежит в ProgramData, где файл может создать любой, а мы по нему запускаем службы и программы от админа:
/// верим только файлу, которым владеет администратор или SYSTEM (так создаёт его повышенный диспетчер).
fn admin_owned(path: &Path) -> bool {
    use std::os::windows::ffi::OsStrExt;
    use windows_sys::Win32::{
        Foundation::LocalFree,
        Security::{Authorization::{GetNamedSecurityInfoW, SE_FILE_OBJECT}, IsWellKnownSid, OWNER_SECURITY_INFORMATION, PSECURITY_DESCRIPTOR, PSID, WinBuiltinAdministratorsSid, WinLocalSystemSid},
    };
    let p: Vec<u16> = path.as_os_str().encode_wide().chain([0]).collect();
    let (mut owner, mut sd): (PSID, PSECURITY_DESCRIPTOR) = (null_mut(), null_mut());
    if unsafe { GetNamedSecurityInfoW(p.as_ptr(), SE_FILE_OBJECT, OWNER_SECURITY_INFORMATION, &mut owner, null_mut(), null_mut(), null_mut(), &mut sd) } != 0 {
        return false;
    }
    let ok = unsafe { IsWellKnownSid(owner, WinBuiltinAdministratorsSid) != 0 || IsWellKnownSid(owner, WinLocalSystemSid) != 0 };
    unsafe { LocalFree(sd) };
    ok
}

fn read_profile() -> Option<(Id, Vec<String>, Vec<String>)> {
    let f = profile_file();
    if !admin_owned(&f) {
        return None;
    }
    fs::read_to_string(f).ok().and_then(|t| parse_profile(&t))
}

fn write_profile(text: &str) -> Result<(), String> {
    let f = profile_file();
    // чужой файл перезаписывать нельзя: владелец остался бы прежним
    if f.exists() && !admin_owned(&f) {
        fs::remove_file(&f).map_err(|e| e.to_string())?;
    }
    fs::create_dir_all(f.parent().unwrap()).and_then(|_| fs::write(&f, text)).map_err(|e| e.to_string())
}

fn active_profile() -> Option<Id> {
    read_profile().map(|p| p.0)
}

/// Все процессы: (PID, имя в нижнем регистре, путь к exe).
fn processes() -> Vec<(u32, String, Option<String>)> {
    use sysinfo::{ProcessRefreshKind, ProcessesToUpdate, System, UpdateKind};
    let Ok(mut s) = System::new() else { return vec![] };
    s.refresh_processes_specifics(ProcessesToUpdate::All, true, ProcessRefreshKind::nothing().with_exe(UpdateKind::Always));
    s.processes().iter().map(|(pid, p)| (pid.as_u32(), p.name().to_string_lossy().to_lowercase(), p.exe().map(|e| e.display().to_string()))).collect()
}

fn profile_on(id: Id, donors: &[u32]) -> Result<String, String> {
    if active_profile().is_some() {
        profile_off(donors)?;
    }
    let (svcs, procs) = if id == Id::Game { (GAME_SVCS, GAME_PROCS) } else { (WORK_SVCS, WORK_PROCS) };
    let running: Vec<String> = sys::services().into_iter().filter(|s| s.running).map(|s| s.name).collect();
    let svcs: Vec<&str> = svcs.iter().copied().filter(|s| running.iter().any(|r| r.eq_ignore_ascii_case(s))).collect();
    // (pid, команда для запуска обратно)
    let targets: Vec<(u32, Option<String>)> = processes()
        .into_iter()
        .filter_map(|(pid, name, exe)| {
            let (_, again) = procs.iter().find(|p| p.0 == name)?;
            let cmd = again.zip(exe).map(|(args, exe)| if args.is_empty() { format!("\"{exe}\"") } else { format!("\"{exe}\" {args}") });
            Some((pid, cmd))
        })
        .collect();
    let add = |runs: &mut Vec<String>, cmd: &String| {
        if !runs.contains(cmd) {
            runs.push(cmd.clone());
        }
    };
    // файл отмены — до изменений: не записался (или нас прервали), значит, ничего не тронуто без следа
    let mut runs: Vec<String> = vec![];
    targets.iter().filter_map(|t| t.1.as_ref()).for_each(|c| add(&mut runs, c));
    write_profile(&profile_text(id, &svcs, &runs))?;
    let stopped: Vec<&str> = svcs.into_iter().filter(|s| sys::service_ctl(s, false).is_ok()).collect();
    let mut closed = 0;
    runs.clear();
    for (pid, cmd) in &targets {
        if sys::kill(*pid) {
            closed += 1;
            if let Some(c) = cmd {
                add(&mut runs, c);
            }
        }
    }
    write_profile(&profile_text(id, &stopped, &runs))?;
    let stopped = stopped.len();
    Ok(tf!("остановлено служб: {stopped}, закрыто процессов: {closed}", "{stopped} services stopped, {closed} processes closed", ja: "{stopped} 個のサービスを停止、{closed} 個のプロセスを終了しました", pt: "{stopped} serviços parados, {closed} processos fechados", zh: "已停止 {stopped} 个服务，关闭 {closed} 个进程", es: "{stopped} servicios detenidos, {closed} procesos cerrados", de: "{stopped} Dienste beendet, {closed} Prozesse geschlossen", fr: "{stopped} services arrêtés, {closed} processus fermés", tr: "{stopped} hizmet durduruldu, {closed} işlem kapatıldı", tw: "已停止 {stopped} 項服務，關閉 {closed} 個處理程序", uk: "зупинено служб: {stopped}, закрито процесів: {closed}"))
}

fn profile_off(donors: &[u32]) -> Result<String, String> {
    let f = profile_file();
    let Some((_, svcs, runs)) = read_profile() else {
        return Ok(t!("профиль не был включён", "no profile was on", ja: "オンのプロファイルはありませんでした", pt: "nenhum perfil estava ligado", zh: "当时没有启用任何配置", es: "no había ningún perfil activo", de: "kein Profil war aktiv", fr: "aucun profil n’était activé", tr: "açık profil yoktu", tw: "目前未啟用任何設定檔", uk: "жоден профіль не був увімкнений").into());
    };
    let started = svcs.iter().filter(|s| sys::service_ctl(s, true).is_ok()).count();
    let mut launched = 0;
    for r in &runs {
        if sys::run_unelevated(donors, r) {
            launched += 1;
        } else if let Some(exe) = r.strip_prefix('"').and_then(|x| x.split('"').next()) {
            // без донора: программа запускается с обычными правами, но без аргументов
            launched += winrust_common::launch::program(exe) as usize;
        }
    }
    fs::remove_file(&f).map_err(|e| e.to_string())?;
    Ok(tf!("запущено служб: {started}, программ: {launched}", "{started} services and {launched} programs started again", ja: "{started} 個のサービスと {launched} 個のプログラムを再び起動しました", pt: "{started} serviços e {launched} programas iniciados de novo", zh: "已重新启动 {started} 个服务和 {launched} 个程序", es: "{started} servicios y {launched} programas iniciados de nuevo", de: "{started} Dienste und {launched} Programme wieder gestartet", fr: "{started} services et {launched} programmes redémarrés", tr: "{started} hizmet ve {launched} program yeniden başlatıldı", tw: "已重新啟動 {started} 項服務與 {launched} 個程式", uk: "запущено служб: {started}, програм: {launched}"))
}

// ---------- процессы оболочки ----------

const SHELL_EXES: [&str; 4] = ["StartMenuExperienceHost.exe", "Widgets.exe", "WidgetService.exe", "PhoneExperienceHost.exe"];
const IFEO: &str = r"SOFTWARE\Microsoft\Windows NT\CurrentVersion\Image File Execution Options";

/// Вместо процесса Windows запускает systray.exe: он ничего не показывает и сразу завершается.
fn noop_debugger() -> String {
    format!(r"{}\System32\systray.exe", std::env::var("SystemRoot").unwrap_or_else(|_| r"C:\Windows".into()))
}

fn w(s: &str) -> Vec<u16> {
    s.encode_utf16().chain(Some(0)).collect()
}

fn debugger(exe: &str) -> Option<String> {
    let mut k: HKEY = null_mut();
    if unsafe { RegOpenKeyExW(HKEY_LOCAL_MACHINE, w(&format!(r"{IFEO}\{exe}")).as_ptr(), 0, KEY_READ, &mut k) } != 0 {
        return None;
    }
    let mut buf = [0u16; 1024];
    let mut len = (buf.len() * 2) as u32;
    let mut ty = 0u32;
    let rc = unsafe { RegQueryValueExW(k, w("Debugger").as_ptr(), null_mut(), &mut ty, buf.as_mut_ptr() as *mut u8, &mut len) };
    unsafe { RegCloseKey(k) };
    (rc == 0 && ty == REG_SZ).then(|| String::from_utf16_lossy(&buf[..len as usize / 2]).trim_end_matches('\0').to_string())
}

fn ours(v: &str) -> bool {
    v.to_lowercase().ends_with(r"\system32\systray.exe")
}

fn shell_blocked() -> bool {
    SHELL_EXES.iter().all(|e| debugger(e).is_some_and(|d| ours(&d)))
}

fn shell_set(on: bool) -> Result<String, String> {
    let mut n = 0;
    for exe in SHELL_EXES {
        let key = w(&format!(r"{IFEO}\{exe}"));
        let cur = debugger(exe);
        let rc = if on {
            if cur.as_deref().is_some_and(|d| !ours(d)) {
                continue; // чужой Debugger (отладчик, другая программа): не наш
            }
            let v = w(&noop_debugger());
            let rc = unsafe { RegSetKeyValueW(HKEY_LOCAL_MACHINE, key.as_ptr(), w("Debugger").as_ptr(), REG_SZ, v.as_ptr() as *const _, (v.len() * 2) as u32) };
            processes().iter().filter(|p| p.1.eq_ignore_ascii_case(exe)).for_each(|p| { sys::kill(p.0); });
            rc
        } else if cur.as_deref().is_some_and(ours) {
            unsafe { RegDeleteKeyValueW(HKEY_LOCAL_MACHINE, key.as_ptr(), w("Debugger").as_ptr()) }
        } else {
            continue;
        };
        if rc != 0 {
            return Err(tf!("{exe}: ошибка реестра {rc}", "{exe}: registry error {rc}", ja: "{exe}: レジストリ エラー {rc}", pt: "{exe}: erro de registro {rc}", zh: "{exe}：注册表错误 {rc}", es: "{exe}: error del registro {rc}", de: "{exe}: Registrierungsfehler {rc}", fr: "{exe} : erreur de registre {rc}", tr: "{exe}: kayıt defteri hatası {rc}", tw: "{exe}：登錄檔錯誤 {rc}", uk: "{exe}: помилка реєстру {rc}"));
        }
        n += 1;
    }
    Ok(if on { tf!("заблокировано процессов: {n}", "{n} processes blocked", ja: "{n} 個のプロセスをブロックしました", pt: "{n} processos bloqueados", zh: "已阻止 {n} 个进程", es: "{n} procesos bloqueados", de: "{n} Prozesse blockiert", fr: "{n} processus bloqués", tr: "{n} işlem engellendi", tw: "已封鎖 {n} 個處理程序", uk: "заблоковано процесів: {n}") } else { tf!("разблокировано процессов: {n}", "{n} processes unblocked", ja: "{n} 個のプロセスのブロックを解除しました", pt: "{n} processos desbloqueados", zh: "已解除阻止 {n} 个进程", es: "{n} procesos desbloqueados", de: "{n} Prozesse freigegeben", fr: "{n} processus débloqués", tr: "{n} işlemin engeli kaldırıldı", tw: "已解除封鎖 {n} 個處理程序", uk: "розблоковано процесів: {n}") })
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn profile_file_round_trip() {
        let t = "game\nsvc|wuauserv\nrun|\"C:\\Users\\a\\OneDrive.exe\" /background\nsvc|BITS\n";
        let (id, svcs, runs) = parse_profile(t).unwrap();
        assert_eq!(id, Id::Game);
        assert_eq!(svcs, ["wuauserv", "BITS"]);
        assert_eq!(runs, ["\"C:\\Users\\a\\OneDrive.exe\" /background"]);
        assert_eq!(parse_profile("junk\n"), None);
        assert_eq!(parse_profile(""), None);
        let written = profile_text(Id::Work, &["BITS"], &["\"a.exe\"".into()]);
        assert_eq!(parse_profile(&written), Some((Id::Work, vec!["BITS".into()], vec!["\"a.exe\"".into()])));
        assert!(!admin_owned(Path::new(r"C:\no such file")));
    }

    #[test]
    fn keys_round_trip_and_lists_are_lower_case() {
        for id in ALL {
            assert_eq!(Id::from_key(id.key()), Some(id));
            assert!(!id.title().is_empty() && !id.desc().is_empty());
        }
        for (p, _) in GAME_PROCS.iter().chain(WORK_PROCS) {
            assert_eq!(*p, p.to_lowercase(), "имена процессов сравниваются в нижнем регистре");
        }
        assert!(ours(r"C:\WINDOWS\System32\systray.exe") && !ours("cmd.exe /c exit"));
    }

    #[test]
    fn needs_admin_without_it() {
        assert!(matches!(state(Id::Game, false), State::Unavailable(_)));
    }

    #[test]
    fn the_hosts_marker_is_found_between_the_rest_of_the_file() {
        let block = b"127.0.0.1 localhost\r\n# >>> WinRust DNS block >>>\r\n0.0.0.0 ad.example\r\n# <<< WinRust DNS block <<<\r\n";
        assert!(has_hosts_marker(block));
        assert!(has_hosts_marker(b"# >>> WinRust DNS block >>>"));
        assert!(!has_hosts_marker(b"127.0.0.1 localhost"));
        assert!(!has_hosts_marker(b"# >>> WinRust DNS block")); // cut off mid-marker: no block
        assert!(!has_hosts_marker(b""));
    }

    #[test]
    fn vbs_row_names_the_reboot_when_states_disagree() {
        use super::vbs_restart_note;
        // configured off, still running (and the other way): the note appears
        assert!(vbs_restart_note(false, true).is_some());
        assert!(vbs_restart_note(true, false).is_some());
        // the two notes never agree with each other's direction
        assert_ne!(vbs_restart_note(false, true), vbs_restart_note(true, false));
        // the states agree: no note, the plain On/Off stands
        assert_eq!(vbs_restart_note(true, true), None);
        assert_eq!(vbs_restart_note(false, false), None);
    }
}
