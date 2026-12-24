//! Standalone Versus match server.
//! Usage: versus-server [bind_addr ...]   (default 127.0.0.1:7777; several addresses allowed)

#[tokio::main]
async fn main() -> std::io::Result<()> {
    let mut addrs: Vec<String> = std::env::args().skip(1).collect();
    if addrs.is_empty() {
        addrs.push("127.0.0.1:7777".into());
    }
    versus::server::run(addrs).await
}
