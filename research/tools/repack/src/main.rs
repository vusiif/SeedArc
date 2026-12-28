// SPDX-License-Identifier: GPL-3.0-or-later
// repack_rs pre|post|lenc|ldec <in> <out>: one step of the V2-F6 stage B measurement.
// A blob file is a list of (u32 LE length, bytes).
//   pre   raw DEFLATE streams -> per stream: status (empty = ok, else why not), plaintext, corrections
//   post  plaintext, corrections, ... -> raw DEFLATE streams
//   prec  as pre, but fed 1 MiB at a time without the default effort limit; per stream: status, then
//         the number of pieces as a decimal text, then plaintext and corrections of each piece
//   posc  number of pieces, plaintext, corrections, ... -> raw DEFLATE streams
//   lenc  JPEG -> Lepton     ldec  Lepton -> JPEG     (whole files, one thread, one partition)
// Prints {"wall":s,"cpu":s} of the codec calls alone; reading and writing files is not counted.
use std::{fs, io::Cursor, panic, process::exit, time::Instant};

fn read_blobs(data: &[u8]) -> Vec<&[u8]> {
    let (mut at, mut out) = (0, Vec::new());
    while at < data.len() {
        let n = u32::from_le_bytes(data[at..at + 4].try_into().unwrap()) as usize;
        out.push(&data[at + 4..at + 4 + n]);
        at += 4 + n;
    }
    out
}

fn put(out: &mut Vec<u8>, blob: &[u8]) {
    out.extend_from_slice(&u32::try_from(blob.len()).unwrap().to_le_bytes());
    out.extend_from_slice(blob);
}

fn pre(stream: &[u8]) -> Result<(Vec<u8>, Vec<u8>), String> {
    // The caller checks every file in a process of its own, so the built-in check is off.
    let config = preflate_rs::PreflateConfig { verify_compression: false, ..Default::default() };
    let (r, plain) = preflate_rs::preflate_whole_deflate_stream(stream, &config)
        .map_err(|e| format!("{:?}", e.exit_code()))?;
    if r.compressed_size != stream.len() {
        return Err("Length".into());
    }
    Ok((plain.text().to_vec(), r.corrections))
}

fn pre_chunked(stream: &[u8]) -> Result<Vec<(Vec<u8>, Vec<u8>)>, String> {
    const PIECE: usize = 1 << 20;
    let config = preflate_rs::PreflateConfig {
        verify_compression: false, compression_effort_limit: None, ..Default::default() };
    let mut p = preflate_rs::PreflateStreamProcessor::new(&config);
    let (mut at, mut size, mut out) = (0, PIECE, Vec::new());
    while !p.is_done() {
        let end = (at + size).min(stream.len());
        match p.decompress(&stream[at..end]) {
            Ok(r) => {
                at += r.compressed_size;
                size = PIECE;
                out.push((p.plain_text().text().to_vec(), r.corrections));
                p.shrink_to_dictionary();
            }
            // a block longer than the piece: offer more
            Err(e) if e.exit_code() == preflate_rs::ExitCode::ShortRead && end < stream.len() => size += PIECE,
            Err(e) => return Err(format!("{:?}", e.exit_code())),
        }
    }
    if at == stream.len() { Ok(out) } else { Err("Length".into()) }
}

fn post_chunked(blobs: &[&[u8]], out: &mut Vec<u8>) -> Result<(), String> {
    let mut i = 0;
    while i < blobs.len() {
        let n: usize = std::str::from_utf8(blobs[i]).unwrap().parse().unwrap();
        let (mut r, mut s) = (preflate_rs::RecreateStreamProcessor::new(), Vec::new());
        for p in blobs[i + 1..i + 1 + 2 * n].chunks(2) {
            let (bytes, _) = r.recompress(&mut Cursor::new(p[0]), p[1])
                .map_err(|e| format!("{:?}", e.exit_code()))?;
            s.extend_from_slice(&bytes);
        }
        put(out, &s);
        i += 1 + 2 * n;
    }
    Ok(())
}

fn main() {
    let a: Vec<String> = std::env::args().collect();
    let input = fs::read(&a[2]).unwrap();
    let mut features = lepton_jpeg::EnabledFeatures::compat_lepton_vector_write();
    features.max_partitions = 1;
    features.max_processor_threads = 1;
    let pool = lepton_jpeg::SingleThreadPool::default();
    let mut out = Vec::new();
    let (wall, cpu) = (Instant::now(), cpu_time::ProcessTime::now());
    let result: Result<(), String> = match a[1].as_str() {
        "pre" => {
            for s in read_blobs(&input) {
                match panic::catch_unwind(|| pre(s)).unwrap_or_else(|_| Err("panic".into())) {
                    Ok((plain, corrections)) => {
                        put(&mut out, b"");
                        put(&mut out, &plain);
                        put(&mut out, &corrections);
                    }
                    Err(why) => {
                        put(&mut out, why.as_bytes());
                        put(&mut out, b"");
                        put(&mut out, b"");
                    }
                }
            }
            Ok(())
        }
        "post" => read_blobs(&input).chunks(2).try_for_each(|p| {
            let s = preflate_rs::recreate_whole_deflate_stream(p[0], p[1])
                .map_err(|e| format!("{:?}", e.exit_code()))?;
            put(&mut out, &s);
            Ok(())
        }),
        "prec" => {
            for s in read_blobs(&input) {
                match panic::catch_unwind(|| pre_chunked(s)).unwrap_or_else(|_| Err("panic".into())) {
                    Ok(pieces) => {
                        put(&mut out, b"");
                        put(&mut out, pieces.len().to_string().as_bytes());
                        for (plain, corrections) in &pieces {
                            put(&mut out, plain);
                            put(&mut out, corrections);
                        }
                    }
                    Err(why) => put(&mut out, why.as_bytes()),
                }
            }
            Ok(())
        }
        "posc" => post_chunked(&read_blobs(&input), &mut out),
        "lenc" => lepton_jpeg::encode_lepton(
            &mut Cursor::new(&input), &mut Cursor::new(&mut out), &features, &pool)
            .map(|_| ()).map_err(|e| format!("{:?}", e.exit_code())),
        "ldec" => lepton_jpeg::decode_lepton(
            &mut Cursor::new(&input), &mut out, &features, &pool)
            .map(|_| ()).map_err(|e| format!("{:?}", e.exit_code())),
        _ => Err("usage".into()),
    };
    let (wall, cpu) = (wall.elapsed().as_secs_f64(), cpu.elapsed().as_secs_f64());
    if let Err(why) = result {
        println!("{{\"error\":\"{why}\",\"wall\":{wall:.6},\"cpu\":{cpu:.6}}}");
        exit(3);
    }
    fs::write(&a[3], &out).unwrap();
    println!("{{\"wall\":{wall:.6},\"cpu\":{cpu:.6}}}");
}
