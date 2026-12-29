//! pty.rs — one ConPTY session: spawn the shell attached to a pseudo console, pump its output
//! into a shared buffer the GUI timer drains, carry keystrokes to it, resize and shut it down.
//! Windows-only on purpose; the pure halves (vt.rs / config.rs) carry the host tests.

use std::{
    ptr::{null, null_mut},
    sync::{
        Arc, Mutex,
        atomic::{AtomicBool, Ordering},
    },
};
use windows_sys::Win32::{
    Foundation::{CloseHandle, HANDLE},
    Storage::FileSystem::{ReadFile, WriteFile},
    System::{
        Console::{ClosePseudoConsole, COORD, CreatePseudoConsole, HPCON, ResizePseudoConsole},
        Pipes::CreatePipe,
        Threading::{
            CREATE_UNICODE_ENVIRONMENT, CreateProcessW, DeleteProcThreadAttributeList,
            EXTENDED_STARTUPINFO_PRESENT, GetExitCodeProcess, InitializeProcThreadAttributeList,
            INFINITE, LPPROC_THREAD_ATTRIBUTE_LIST, PROCESS_INFORMATION, ProcThreadAttributePseudoConsole,
            TerminateProcess, UpdateProcThreadAttribute, WaitForSingleObject,
        },
    },
};

fn wide(s: &str) -> Vec<u16> {
    s.encode_utf16().chain([0]).collect()
}

pub struct Pty {
    hpc: HPCON,
    input: HANDLE,
    proc: HANDLE,
    buf: Arc<Mutex<Vec<u8>>>,
    exited: Arc<AtomicBool>,
    code: Arc<Mutex<Option<u32>>>,
    io_lock: Arc<Mutex<()>>,
}

impl Pty {
    /// Spawns `cmd` (a full command line) attached to a fresh ConPTY of `cols`x`rows` cells.
    /// `cwd` empty = inherit ours.
    pub fn spawn(cols: usize, rows: usize, cmd: &str, cwd: &str) -> Result<Pty, String> {
        let mut out_read: HANDLE = null_mut();
        let mut out_write: HANDLE = null_mut();
        let mut in_read: HANDLE = null_mut();
        let mut in_write: HANDLE = null_mut();
        unsafe {
            if CreatePipe(&mut out_read, &mut out_write, null(), 0) == 0 {
                return Err("CreatePipe (out)".into());
            }
            if CreatePipe(&mut in_read, &mut in_write, null(), 0) == 0 {
                return Err("CreatePipe (in)".into());
            }
            let mut hpc: HPCON = 0;
            let size = COORD { X: cols as i16, Y: rows as i16 };
            let hr = CreatePseudoConsole(size, in_read, out_write, 0, &mut hpc);
            if hr != 0 {
                return Err(format!("CreatePseudoConsole: 0x{hr:08x}"));
            }
            // the ConPTY owns the ends it was given; ours must go
            let _ = CloseHandle(in_read);
            let _ = CloseHandle(out_write);

            // windows-sys carries no InitializeStartupInfoAttachedToPseudoConsole helper, so the
            // attribute list is built by hand: the ConPTY handle rides in as attribute 22.
            let mut needed: usize = 0;
            let _ = InitializeProcThreadAttributeList(null_mut(), 1, 0, &mut needed);
            let mut list_buf = vec![0u8; needed.max(64)];
            let list = list_buf.as_mut_ptr() as LPPROC_THREAD_ATTRIBUTE_LIST;
            let mut psi: windows_sys::Win32::System::Threading::STARTUPINFOEXW = std::mem::zeroed();
            psi.StartupInfo.cb = std::mem::size_of::<windows_sys::Win32::System::Threading::STARTUPINFOEXW>() as u32;
            if InitializeProcThreadAttributeList(list, 1, 0, &mut needed) == 0
                || UpdateProcThreadAttribute(
                    list,
                    0,
                    ProcThreadAttributePseudoConsole as usize,
                    &hpc as *const HPCON as *const core::ffi::c_void,
                    std::mem::size_of::<HPCON>(),
                    null_mut(),
                    null(),
                ) == 0
            {
                ClosePseudoConsole(hpc);
                return Err("thread attribute list".into());
            }
            psi.lpAttributeList = list;

            let mut cmdline = wide(cmd);
            let cwd_w = if cwd.is_empty() { None } else { Some(wide(cwd)) };
            let mut pi: PROCESS_INFORMATION = std::mem::zeroed();
            let ok = CreateProcessW(
                null(),
                cmdline.as_mut_ptr(),
                null(),
                null(),
                0,
                EXTENDED_STARTUPINFO_PRESENT | CREATE_UNICODE_ENVIRONMENT,
                null(),
                cwd_w.as_ref().map(|w| w.as_ptr()).unwrap_or(null()),
                &psi.StartupInfo,
                &mut pi,
            );
            if ok == 0 {
                let err = windows_sys::Win32::Foundation::GetLastError();
                ClosePseudoConsole(hpc);
                return Err(format!("CreateProcessW failed for {cmd} (error {err})"));
            }
            DeleteProcThreadAttributeList(list);
            let _ = CloseHandle(pi.hThread);

            let pty = Pty {
                hpc,
                input: in_write,
                proc: pi.hProcess,
                buf: Arc::new(Mutex::new(Vec::with_capacity(64 * 1024))),
                exited: Arc::new(AtomicBool::new(false)),
                code: Arc::new(Mutex::new(None)),
                io_lock: Arc::new(Mutex::new(())),
            };
            pty.start_threads(out_read as usize, pi.hProcess as usize);
            Ok(pty)
        }
    }

    /// The two background threads, launched with Send usized handles (HANDLE itself is a raw
    /// pointer, and a closure that captures one is not Send).
    /// - the pump: everything the shell prints lands in the shared buffer;
    /// - the watcher: marks the tab dead and stores the exit code when the shell goes away.
    fn start_threads(&self, out_read: usize, hproc: usize) {
        let buf = self.buf.clone();
        let exited = self.exited.clone();
        let code = self.code.clone();
        std::thread::spawn(move || {
            let out_read = out_read as HANDLE;
            let mut chunk = [0u8; 16384];
            unsafe {
                loop {
                    let mut got: u32 = 0;
                    if ReadFile(out_read, chunk.as_mut_ptr(), chunk.len() as u32, &mut got, null_mut()) == 0 || got == 0 {
                        break; // the pty closed
                    }
                    if let Ok(mut b) = buf.lock() {
                        b.extend_from_slice(&chunk[..got as usize]);
                    }
                }
                let _ = CloseHandle(out_read);
            }
        });
        std::thread::spawn(move || unsafe {
            let hproc = hproc as HANDLE;
            WaitForSingleObject(hproc, INFINITE);
            let mut c: u32 = 0;
            let _ = GetExitCodeProcess(hproc, &mut c);
            *code.lock().unwrap_or_else(|e| e.into_inner()) = Some(c);
            exited.store(true, Ordering::Relaxed);
            let _ = CloseHandle(hproc);
        });
    }

    /// Bytes printed since the last drain.
    pub fn drain(&self) -> Vec<u8> {
        self.buf.lock().map(|mut b| std::mem::take(&mut *b)).unwrap_or_default()
    }

    /// Keystrokes / paste / DSR answers to the shell.
    pub fn write(&self, bytes: &[u8]) {
        if self.exited.load(Ordering::Relaxed) {
            return;
        }
        let _g = self.io_lock.lock();
        unsafe {
            let mut off = 0usize;
            while off < bytes.len() {
                let mut sent: u32 = 0;
                let n = bytes[off..].len().min(8192) as u32;
                if WriteFile(self.input, bytes[off..].as_ptr(), n, &mut sent, null_mut()) == 0 || sent == 0 {
                    break;
                }
                off += sent as usize;
            }
        }
    }

    pub fn resize(&self, cols: usize, rows: usize) {
        unsafe {
            let _ = ResizePseudoConsole(self.hpc, COORD { X: cols.max(2) as i16, Y: rows.max(2) as i16 });
        }
    }

    /// `Some(exit_code)` once the shell is gone, None while it lives.
    pub fn exited(&self) -> Option<u32> {
        self.exited.load(Ordering::Relaxed).then(|| *self.code.lock().unwrap_or_else(|e| e.into_inner())).flatten()
    }
}

impl Drop for Pty {
    fn drop(&mut self) {
        unsafe {
            let _ = TerminateProcess(self.proc, 0);
            ClosePseudoConsole(self.hpc);
            let _ = CloseHandle(self.input);
            let _ = CloseHandle(self.proc);
        }
    }
}
