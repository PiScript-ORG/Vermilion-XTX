// SPDX-License-Identifier: LGPL-3.0-or-later
// Our code (Vermilion). The idea, a guard around every export and a thread with a large stack for the translation, is
// NullMoth's (nvidia-macos-driver 3.2, translator/wrapper/src/lib.rs, LGPL-3.0-or-later).
//
// The plugin calls the exports on the thread that asked for the shader, in every process that uses Metal, WindowServer
// included. Two things in here used to end that process:
// - the translator recurses over the shader's structure, and a secondary thread or a dispatch worker has a 512 KB
//   stack: about 200 `if`s in a row, or 300 nested ones, ran over its end (SIGSEGV);
// - a panic may not leave an `extern "C"` function: Rust aborts the process instead (SIGABRT).
// So the body of an export runs on a thread of its own with a large stack, and a panic there becomes the export's
// failure value with a message in the caller's error buffer. The plugin then treats the shader as one it cannot translate.
// This relies on unwinding: do not build the crate with panic = "abort" (Cargo.toml says so too).
use std::os::raw::c_char;

/// Address space only: a page is used when the recursion first reaches it.
pub const STACK_BYTES: usize = 256 << 20;

struct Carry<T>(T);
// SAFETY: the calling thread only waits (thread::scope) while the worker runs, so what is carried over, raw pointers of
// the C caller among it, is used by one thread at a time and for no longer than the call lasts.
unsafe impl<T> Send for Carry<T> {}
impl<T> Carry<T> {
    fn take(self) -> T { self.0 }
}

fn panic_text(p: &(dyn std::any::Any + Send)) -> String {
    p.downcast_ref::<&str>().map(|s| (*s).to_string())
        .or_else(|| p.downcast_ref::<String>().cloned())
        .unwrap_or_else(|| "no message".to_string())
}

fn write_err(err: *mut c_char, err_len: usize, msg: &str) {
    if err.is_null() || err_len == 0 { return; }
    let n = msg.len().min(err_len - 1);
    // SAFETY: the caller of the export owns err_len bytes at err
    unsafe {
        std::ptr::copy_nonoverlapping(msg.as_ptr(), err.cast::<u8>(), n);
        *err.add(n) = 0;
    }
}

// The worker runs at the caller's quality of service: WindowServer's main thread must not wait for a background thread.
#[cfg(target_os = "macos")]
mod qos {
    extern "C" {
        fn qos_class_self() -> u32;
        fn pthread_set_qos_class_self_np(class: u32, relative_priority: i32) -> i32;
    }
    pub fn of_caller() -> u32 { unsafe { qos_class_self() } }
    pub fn take_over(class: u32) { if class != 0 { unsafe { pthread_set_qos_class_self_np(class, 0); } } }
}
#[cfg(not(target_os = "macos"))]
mod qos {
    pub fn of_caller() -> u32 { 0 }
    pub fn take_over(_: u32) {}
}

/// Runs an export's body on a thread with a large stack and gives back its result, or `fail` with a message in `err`
/// when it panicked. The caller's per-thread settings (threadgroup lengths, sample count) go with it.
pub fn run<R>(err: *mut c_char, err_len: usize, fail: R, body: impl FnOnce() -> R) -> R {
    run_with_stack(STACK_BYTES, err, err_len, fail, body)
}

pub fn run_with_stack<R>(stack: usize, err: *mut c_char, err_len: usize, fail: R, body: impl FnOnce() -> R) -> R {
    let settings = super::ThreadSettings::of_caller();
    let class = qos::of_caller();
    let slot = std::sync::Mutex::new(Some(Carry(body)));
    let done = std::thread::scope(|scope| {
        let worker = std::thread::Builder::new().name("nvmtl-translate".into()).stack_size(stack).spawn_scoped(scope, || {
            qos::take_over(class);
            settings.install();
            let body = slot.lock().ok().and_then(|mut s| s.take());
            body.map(|b| Carry((b.take())()))
        });
        match worker {
            Ok(w) => Some(w.join()),
            Err(e) => { eprintln!("nvmtl_translate: no thread for the translation ({e}); it runs on the caller's stack"); None }
        }
    });
    let done = done.unwrap_or_else(|| {
        let body = slot.lock().ok().and_then(|mut s| s.take());
        std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| body.map(|b| Carry((b.take())()))))
    });
    match done {
        Ok(Some(r)) => r.take(),
        Ok(None) => { write_err(err, err_len, "the translation did not run"); fail }
        Err(p) => {
            let msg = format!("the translator panicked: {}", panic_text(&*p));
            eprintln!("nvmtl_translate: {msg}");
            write_err(err, err_len, &msg);
            fail
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::ffi::CStr;

    fn text(b: &[c_char]) -> String { unsafe { CStr::from_ptr(b.as_ptr()) }.to_str().unwrap().to_string() }

    #[test]
    fn a_result_comes_back_and_no_message_is_written() {
        let mut err = [0 as c_char; 64];
        let (p, n) = (err.as_mut_ptr(), err.len());
        assert_eq!(run(p, n, -1, || 7), 7);
        assert_eq!(text(&err), "");
    }

    #[test]
    fn a_panic_becomes_the_failure_value_and_a_message() {
        let mut err = [0 as c_char; 64];
        let (p, n) = (err.as_mut_ptr(), err.len());
        assert_eq!(run(p, n, -1, || -> i32 { panic!("shape {}", 3) }), -1);
        assert_eq!(text(&err), "the translator panicked: shape 3");
        // the message is cut to the caller's buffer, and a caller without one is fine
        let mut tiny = [1 as c_char; 5];
        let (p, n) = (tiny.as_mut_ptr(), tiny.len());
        assert_eq!(run(p, n, -1, || -> i32 { panic!("x") }), -1);
        assert_eq!(text(&tiny), "the ");
        assert_eq!(run(std::ptr::null_mut(), 0, -1, || -> i32 { panic!("x") }), -1);
    }

    #[test]
    fn a_thread_that_cannot_be_made_still_gets_an_answer() {
        // more address space than any process has: the thread is refused and the body runs on the caller's stack
        let mut err = [0 as c_char; 64];
        let (p, n) = (err.as_mut_ptr(), err.len());
        assert_eq!(run_with_stack(1 << 62, p, n, -1, || 7), 7);
        assert_eq!(run_with_stack(1 << 62, p, n, -1, || -> i32 { panic!("here") }), -1);
        assert_eq!(text(&err), "the translator panicked: here");
    }
}
