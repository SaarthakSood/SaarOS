//! Tiny hand-rolled JSON writer (no serde, so it works in no_std).
use crate::manager::TrashItem;
use crate::vfs::{Entry, Kind, Meta};
use alloc::{format, string::String};

pub fn escape(s: &str, out: &mut String) {
    out.push('"');
    for c in s.chars() {
        match c {
            '"' => out.push_str("\\\""),
            '\\' => out.push_str("\\\\"),
            '\n' => out.push_str("\\n"),
            '\r' => out.push_str("\\r"),
            '\t' => out.push_str("\\t"),
            c if (c as u32) < 0x20 => out.push_str(&format!("\\u{:04x}", c as u32)),
            c => out.push(c),
        }
    }
    out.push('"');
}

fn kind(k: Kind) -> &'static str {
    match k {
        Kind::Dir => "dir",
        Kind::File => "file",
    }
}

fn meta_fields(m: &Meta, out: &mut String) {
    out.push_str(&format!(
        "\"kind\":\"{}\",\"size\":{},\"modified\":{}",
        kind(m.kind),
        m.size,
        m.modified
    ));
}

pub fn entries(v: &[Entry]) -> String {
    let mut s = String::from("[");
    for (i, e) in v.iter().enumerate() {
        if i > 0 {
            s.push(',');
        }
        s.push_str("{\"name\":");
        escape(&e.name, &mut s);
        s.push(',');
        meta_fields(&e.meta, &mut s);
        s.push('}');
    }
    s.push(']');
    s
}

pub fn paths(v: &[String]) -> String {
    let mut s = String::from("[");
    for (i, p) in v.iter().enumerate() {
        if i > 0 {
            s.push(',');
        }
        escape(p, &mut s);
    }
    s.push(']');
    s
}

pub fn trash(v: &[TrashItem]) -> String {
    let mut s = String::from("[");
    for (i, t) in v.iter().enumerate() {
        if i > 0 {
            s.push(',');
        }
        s.push_str(&format!("{{\"id\":{},\"name\":", t.id));
        escape(&t.name, &mut s);
        s.push_str(",\"original_dir\":");
        escape(&t.original_dir, &mut s);
        s.push('}');
    }
    s.push(']');
    s
}

pub fn meta(path: &str, m: &Meta) -> String {
    let mut s = String::from("{\"path\":");
    escape(path, &mut s);
    s.push(',');
    meta_fields(m, &mut s);
    s.push('}');
    s
}
