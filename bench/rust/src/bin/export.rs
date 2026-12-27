//! Independent CairoZero trace and memory exports from the public runner.
use cairo_vm::cairo_run::{
    cairo_run, cairo_run_pie, write_encoded_memory, write_encoded_trace, Cairo0RunConfig,
};
use cairo_vm::hint_processor::builtin_hint_processor::builtin_hint_processor_definition::BuiltinHintProcessor;
use cairo_vm::types::{layout_name::LayoutName, relocatable::MaybeRelocatable};
use cairo_vm::vm::runners::{
    cairo_pie::CairoPie,
    cairo_runner::{CairoRunner, RunResources},
};
use serde_json::{json, Value};
use std::{env, fs, io::BufWriter, io::Write, path::Path};

/// What the adapter of STWO reads from a finished runner, before any relocation:
/// rows, cells, sizes and the public cells of each segment.
fn segments(runner: &CairoRunner) -> Value {
    let rows: Vec<_> = runner
        .get_relocatable_trace()
        .unwrap()
        .iter()
        .map(|r| json!([r.pc.segment_index, r.pc.offset, r.ap, r.fp]))
        .collect();
    let data = runner.get_relocatable_memory();
    let used: Vec<_> = data.iter().map(Vec::len).collect();
    let known = &runner.vm.segments;
    let sizes: Vec<_> = (0..data.len())
        .map(|i| known.get_segment_size(i).unwrap())
        .collect();
    let mut cells = Vec::new();
    for i in 0..data.len() {
        for (offset, page) in known.public_memory_offsets.get(&i).into_iter().flatten() {
            assert_eq!(*page, 0, "a program without hints has one page");
            cells.push(json!([i, offset]));
        }
    }
    let data: Vec<Vec<_>> = data
        .iter()
        .map(|segment| segment.iter().map(cell).collect())
        .collect();
    json!({"rows": rows, "data": data, "used": used, "sizes": sizes, "cells": cells})
}

fn cell(value: &Option<MaybeRelocatable>) -> Value {
    match value {
        None => Value::Null,
        Some(MaybeRelocatable::Int(x)) => json!({"felt": x.to_string()}),
        Some(MaybeRelocatable::RelocatableValue(a)) => json!({"ptr": [a.segment_index, a.offset]}),
    }
}

fn main() {
    let mut argv: Vec<_> = env::args().collect();
    let padded = argv.last().map(String::as_str) != Some("--no-padding");
    if !padded {
        argv.pop();
    }
    let layout = match &argv[1..] {
        [_, _] if padded => None,
        [_, _, option, name] if option == "--proof" => Some(match (name.as_str(), padded) {
            ("plain", true) => LayoutName::plain,
            ("small", true) => LayoutName::small,
            ("all_cairo_stwo", false) => LayoutName::all_cairo_stwo,
            ("stwo_no_ecop", false) => LayoutName::stwo_no_ecop,
            _ => panic!("expected plain or small, or without padding a layout of STWO"),
        }),
        _ => panic!("export program.json output_directory [--proof LAYOUT [--no-padding]]"),
    };
    let output = Path::new(&argv[2]);
    let bytes = fs::read(&argv[1]).unwrap();
    let config = Cairo0RunConfig {
        proof_mode: layout.is_some(),
        layout: layout.unwrap_or(LayoutName::all_cairo),
        allow_missing_builtins: Some(false),
        trace_enabled: true,
        relocate_mem: true,
        secure_run: Some(true),
        // As vm_runner of the provers asks for it.
        disable_trace_padding: !padded,
        fill_holes: !padded,
        ..Default::default()
    };
    let runner = if argv[1].ends_with(".pie") {
        assert!(
            !config.proof_mode,
            "Cairo PIE replay requires execution mode"
        );
        let pie = CairoPie::from_bytes(&bytes).unwrap();
        let mut processor = BuiltinHintProcessor::new(
            Default::default(),
            RunResources::new(pie.execution_resources.n_steps),
        );
        cairo_run_pie(&pie, &config, &mut processor).unwrap()
    } else {
        cairo_run(&bytes, &config, &mut BuiltinHintProcessor::new_empty()).unwrap()
    };
    if !padded {
        let raw = serde_json::to_vec(&segments(&runner)).unwrap();
        fs::write(output.join("rust.segments.json"), raw).unwrap();
    }
    if config.proof_mode {
        let public = runner.get_air_public_input().unwrap();
        // The runner uses a HashMap for segment names. Canonicalize map
        // order before emitting a reproducible JSON artifact.
        let ordered = serde_json::to_value(public).unwrap();
        let encoded = serde_json::to_vec_pretty(&ordered).unwrap();
        fs::write(output.join("rust.public.json"), encoded).unwrap();
    } else {
        let pie = runner.get_cairo_pie().unwrap();
        pie.run_validity_checks().unwrap();
        pie.write_zip_file(&output.join("rust.pie"), false).unwrap();
    }
    let mut trace = BufWriter::new(fs::File::create(output.join("rust.trace")).unwrap());
    write_encoded_trace(runner.relocated_trace.as_ref().unwrap(), &mut trace).unwrap();
    trace.flush().unwrap();
    let mut mem = BufWriter::new(fs::File::create(output.join("rust.memory")).unwrap());
    write_encoded_memory(&runner.relocated_memory, &mut mem).unwrap();
    mem.flush().unwrap();
}
