//! Independent CairoZero trace and memory exports from the public runner.
use cairo_vm::cairo_run::{
    cairo_run, cairo_run_pie, write_encoded_memory, write_encoded_trace, Cairo0RunConfig,
};
use cairo_vm::hint_processor::builtin_hint_processor::builtin_hint_processor_definition::BuiltinHintProcessor;
use cairo_vm::types::layout_name::LayoutName;
use cairo_vm::vm::runners::{cairo_pie::CairoPie, cairo_runner::RunResources};
use std::{env, fs, io::BufWriter, io::Write, path::Path};

fn main() {
    let argv: Vec<_> = env::args().collect();
    let layout = match &argv[1..] {
        [_, _] => None,
        [_, _, option, name] if option == "--proof" => Some(match name.as_str() {
            "plain" => LayoutName::plain,
            "small" => LayoutName::small,
            _ => panic!("expected plain or small layout"),
        }),
        _ => panic!("export program.json output_directory [--proof plain|small]"),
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
