//! C interface used by the mod: run the match server inside the hosting player's game.

use std::sync::Mutex;

static RUNTIME: Mutex<Option<tokio::runtime::Runtime>> = Mutex::new(None);

/// Start hosting on all interfaces. Returns 0 on success, 1 if the port can't be used,
/// 2 on any other failure. Calling it while already hosting is a no-op.
#[unsafe(no_mangle)]
pub extern "C" fn versus_host_start(port: u16) -> i32 {
    std::panic::catch_unwind(|| {
        let mut slot = RUNTIME.lock().unwrap_or_else(|e| e.into_inner());
        if slot.is_some() {
            return 0;
        }
        let addr = format!("0.0.0.0:{port}");
        // Find out now, not on a background thread, whether the port is free.
        if std::net::TcpListener::bind(&addr).is_err() {
            return 1;
        }
        let Ok(rt) = tokio::runtime::Builder::new_multi_thread().worker_threads(2).enable_all().build() else {
            return 2;
        };
        rt.spawn(versus::server::run(vec![addr]));
        *slot = Some(rt);
        0
    })
    .unwrap_or(2)
}

#[unsafe(no_mangle)]
pub extern "C" fn versus_host_stop() {
    let _ = std::panic::catch_unwind(|| {
        if let Some(rt) = RUNTIME.lock().unwrap_or_else(|e| e.into_inner()).take() {
            rt.shutdown_background();
        }
    });
}
