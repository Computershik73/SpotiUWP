//! Investigation tool, host only: can the core's TLS stack (rustls, ring,
//! Mozilla's roots) reach the hosts the app talks to? Prints the HTTP status
//! of a plain GET to each, or the error.
//!
//! The Windows Phone 8.1 build moved from SChannel to rustls because the
//! phone's SChannel cannot reach accounts.spotify.com (ECDHE-RSA AES-GCM
//! only); this checks the replacement end to end. On the PC it uses the
//! proxy from HTTPS_PROXY, if any.
//!
//!     cargo +nightly run --release --example probe_tls --target x86_64-pc-windows-msvc

const HOSTS: &[&str] = &[
    "https://accounts.spotify.com/",
    "https://apresolve.spotify.com/?type=accesspoint",
    "https://login5.spotify.com/",
    "https://clienttoken.spotify.com/",
    "https://spclient.wg.spotify.com/",
    "https://api-partner.spotify.com/",
    "https://i.scdn.co/image/ab67616d00004851687509244bc2247252a4cc89",
    "https://pickasso.spotifycdn.com/",
    "https://audio4-fa.scdn.co/",
];

#[tokio::main(flavor = "current_thread")]
async fn main() {
    // As the core builds its clients (auth::http_client): reqwest on rustls.
    let http = reqwest::Client::builder()
        .connect_timeout(std::time::Duration::from_secs(15))
        .timeout(std::time::Duration::from_secs(30))
        .build()
        .unwrap();
    for url in HOSTS {
        match http.get(*url).send().await {
            Ok(r) => println!("{:4} {url}", r.status().as_u16()),
            Err(e) => println!("FAIL {url}: {e:?}"),
        }
    }
}
