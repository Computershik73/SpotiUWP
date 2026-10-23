//! Just enough protobuf for the two spclient messages librespot-protocol does
//! not compile: collection2v2's PageRequest and PageResponse (the paging API
//! of the user's library, /collection/v2/paging).

/// A field as read off the wire.
pub enum Field<'a> {
    Varint(u64),
    Bytes(&'a [u8]),
    Other,
}

pub fn put_varint(out: &mut Vec<u8>, mut v: u64) {
    loop {
        let byte = (v & 0x7f) as u8;
        v >>= 7;
        if v == 0 {
            out.push(byte);
            return;
        }
        out.push(byte | 0x80);
    }
}

pub fn put_string(out: &mut Vec<u8>, field: u32, s: &str) {
    if s.is_empty() {
        return;
    }
    put_varint(out, ((field as u64) << 3) | 2);
    put_varint(out, s.len() as u64);
    out.extend_from_slice(s.as_bytes());
}

pub fn put_int(out: &mut Vec<u8>, field: u32, v: u64) {
    put_varint(out, (field as u64) << 3);
    put_varint(out, v);
}

fn get_varint(data: &[u8], pos: &mut usize) -> Option<u64> {
    let mut v = 0u64;
    let mut shift = 0;
    loop {
        let byte = *data.get(*pos)?;
        *pos += 1;
        v |= ((byte & 0x7f) as u64) << shift;
        if byte & 0x80 == 0 {
            return Some(v);
        }
        shift += 7;
        if shift > 63 {
            return None;
        }
    }
}

/// Calls `f(field number, value)` for every field of one message.
pub fn for_each_field<'a>(data: &'a [u8], mut f: impl FnMut(u32, Field<'a>)) -> Option<()> {
    let mut pos = 0;
    while pos < data.len() {
        let key = get_varint(data, &mut pos)?;
        let field = (key >> 3) as u32;
        match key & 7 {
            0 => f(field, Field::Varint(get_varint(data, &mut pos)?)),
            1 => {
                pos += 8;
                f(field, Field::Other)
            }
            2 => {
                let len = get_varint(data, &mut pos)? as usize;
                let end = pos.checked_add(len)?;
                f(field, Field::Bytes(data.get(pos..end)?));
                pos = end;
            }
            5 => {
                pos += 4;
                f(field, Field::Other)
            }
            _ => return None,
        }
    }
    Some(())
}

pub struct CollectionItem {
    pub uri: String,
    pub added_at: u64,
    pub removed: bool,
}

pub struct CollectionPage {
    pub items: Vec<CollectionItem>,
    pub next_token: String,
}

pub fn page_request(username: &str, set: &str, token: &str, limit: u32) -> Vec<u8> {
    let mut out = Vec::new();
    put_string(&mut out, 1, username);
    put_string(&mut out, 2, set);
    put_string(&mut out, 3, token);
    put_int(&mut out, 4, limit as u64);
    out
}

pub fn parse_page(data: &[u8]) -> Option<CollectionPage> {
    let mut page = CollectionPage {
        items: Vec::new(),
        next_token: String::new(),
    };
    for_each_field(data, |field, value| match (field, value) {
        (1, Field::Bytes(item)) => {
            let mut it = CollectionItem {
                uri: String::new(),
                added_at: 0,
                removed: false,
            };
            for_each_field(item, |f, v| match (f, v) {
                (1, Field::Bytes(b)) => it.uri = String::from_utf8_lossy(b).into_owned(),
                (2, Field::Varint(n)) => it.added_at = n,
                (3, Field::Varint(n)) => it.removed = n != 0,
                _ => {}
            });
            if !it.uri.is_empty() {
                page.items.push(it);
            }
        }
        (2, Field::Bytes(b)) => page.next_token = String::from_utf8_lossy(b).into_owned(),
        _ => {}
    })?;
    Some(page)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_request_round_trips_through_the_reader() {
        let req = page_request("user", "collection", "", 50);
        let mut seen = Vec::new();
        for_each_field(&req, |f, v| {
            seen.push(match v {
                Field::Bytes(b) => format!("{f}:{}", String::from_utf8_lossy(b)),
                Field::Varint(n) => format!("{f}={n}"),
                Field::Other => format!("{f}?"),
            })
        })
        .unwrap();
        assert_eq!(seen, ["1:user", "2:collection", "4=50"]);
    }

    #[test]
    fn a_page_is_read() {
        let mut item = Vec::new();
        put_string(&mut item, 1, "spotify:album:x");
        put_int(&mut item, 2, 1700000000);
        let mut page = Vec::new();
        put_varint(&mut page, (1 << 3) | 2);
        put_varint(&mut page, item.len() as u64);
        page.extend_from_slice(&item);
        put_string(&mut page, 2, "next");
        let p = parse_page(&page).unwrap();
        assert_eq!(p.items.len(), 1);
        assert_eq!(p.items[0].uri, "spotify:album:x");
        assert_eq!(p.items[0].added_at, 1700000000);
        assert_eq!(p.next_token, "next");
    }
}

/// collection2v2's WriteRequest with one item: add it, or mark it removed.
pub fn write_request(username: &str, set: &str, uri: &str, added_at: u64, remove: bool) -> Vec<u8> {
    let mut item = Vec::new();
    put_string(&mut item, 1, uri);
    put_int(&mut item, 2, added_at);
    if remove {
        put_int(&mut item, 3, 1);
    }
    let mut out = Vec::new();
    put_string(&mut out, 1, username);
    put_string(&mut out, 2, set);
    put_varint(&mut out, (3 << 3) | 2);
    put_varint(&mut out, item.len() as u64);
    out.extend_from_slice(&item);
    out
}
