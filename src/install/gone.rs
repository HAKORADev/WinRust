//! The uninstall honesty gate: an uninstall that said done but left the plugin on the disk is an error,
//! not a success. Also a test target (std and the t! text only).
use winrust_common::t;

/// The uninstall function said done, but the plugin's own check still says installed: its files are
/// held by a running program or an antivirus, so the removal really did not finish. Saying "removed"
/// then is false success — the row would silently come back at the next start. Name the holder instead.
pub(crate) fn confirm_gone(gone: bool) -> Result<(), String> {
    if gone {
        Ok(())
    } else {
        Err(t!("удаление не завершено: файлы ещё на месте — их держит запущенная программа или антивирус; закройте её или перезагрузитесь и повторите удаление", "the uninstall did not finish: the files are still on the disk — a running program or an antivirus holds them; close it or reboot and remove again", ja: "アンインストールが完了していません: ファイルがまだ残っています — 実行中のプログラムまたはウイルス対策ソフトが使用中です。終了させるか再起動してから、もう一度削除してください", pt: "a desinstalação não foi concluída: os arquivos ainda estão no disco — um programa em execução ou um antivírus os mantém; feche-o ou reinicie e remova novamente", zh: "卸载未完成：文件还在磁盘上——有正在运行的程序或杀毒软件占用着它们；关闭该程序或重启后再重新卸载", es: "la desinstalación no terminó: los archivos siguen en el disco — un programa en ejecución o un antivirus los mantiene; ciérralo o reinicia y quítalo de nuevo", de: "die Deinstallation ist nicht abgeschlossen: die Dateien sind noch auf der Platte — ein laufendes Programm oder ein Antivirenprogramm hält sie; schließe es oder starte neu und entferne erneut", fr: "la désinstallation n’est pas terminée : les fichiers sont encore sur le disque — un programme en cours ou un antivirus les retient ; fermez-le ou redémarrez, puis supprimez à nouveau", tr: "kaldırma bitmedi: dosyalar hâlâ diskte — çalışan bir program ya da bir antivirüs onları tutuyor; kapatın ya da yeniden başlatın ve kaldırmayı yineleyin", tw: "解除安裝未完成：檔案還在磁碟上——有執行中的程式或防毒軟體占用著它們；關閉該程式或重新開機後再解除安裝一次", uk: "видалення не завершено: файли ще на місці — їх утримує запущена програма або антивірус; закрийте її або перезавантажте ПК і повторіть видалення").to_string())
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_removal_that_left_the_plugin_behind_is_an_error() {
        let e = confirm_gone(false).unwrap_err();
        assert!(e.contains("антивирус"), "tests run in Russian: names what holds the files: {e}");
        assert!(e.contains("перезагрузитесь"), "says the remedy: {e}");
    }

    #[test]
    fn a_really_gone_plugin_reports_nothing() {
        assert!(confirm_gone(true).is_ok());
    }
}
