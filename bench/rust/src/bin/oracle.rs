//! Differential test helper for local, trusted raw-CPU fixtures. No hint host.
//! Input and output are JSON Lines. A rejected step has no successor. Rebuild
//! the successful prefix on failure, matching the Lean fixture exporter.
use cairo_vm::types::relocatable::{MaybeRelocatable, Relocatable};
use cairo_vm::vm::vm_core::VirtualMachine;
use cairo_vm::Felt252;
use serde_json::{json, Value};
use std::io::{self, BufRead, Write};
use std::time::Instant;

fn felt(s: &Value) -> Felt252 {
    let text = s.as_str().expect("decimal string");
    let x = Felt252::from_dec_str(text).unwrap();
    assert_eq!(x.to_string(), text, "non-canonical felt");
    x
}

fn number(n: &Value) -> usize {
    n.as_u64().unwrap().try_into().unwrap()
}

struct Image {
    code: Vec<MaybeRelocatable>,
    data: Vec<(Relocatable, MaybeRelocatable)>,
    segments: usize,
    start: [usize; 4],
    steps: usize,
}

fn pointer(row: &Value) -> MaybeRelocatable {
    let seg = isize::try_from(number(&row[0])).unwrap();
    MaybeRelocatable::from((seg, number(&row[1])))
}

impl Image {
    fn parse(case: &Value) -> Self {
        let mut code: Vec<_> = case["program"].as_array().unwrap().iter()
            .map(|word| MaybeRelocatable::Int(felt(word))).collect();
        if let Some(price) = case.get("cost_ptr") {
            code.push(pointer(price));
        }
        let segments = case["data"].as_array().unwrap();
        let mut data = Vec::new();
        for (s, segment) in segments.iter().enumerate() {
            for (i, cell) in segment.as_array().unwrap().iter().enumerate() {
                if cell.is_null() {
                    continue;
                }
                let value = if let Some(ptr) = cell.get("ptr") {
                    pointer(ptr)
                } else {
                    MaybeRelocatable::Int(felt(&cell["felt"]))
                };
                data.push((Relocatable::from(((s + 1) as isize, i)), value));
            }
        }
        let pc = case.get("pc").map_or(0, number);
        Self {
            code, data, segments: segments.len() + 1,
            start: [0, pc, number(&case["ap"]), number(&case["fp"])],
            steps: number(&case["steps"]),
        }
    }

    fn rewind(&self, vm: &mut VirtualMachine) {
        vm.set_pc((0, self.start[1]).into());
        vm.set_ap(self.start[2]);
        vm.set_fp(self.start[3]);
    }

    fn setup(&self) -> VirtualMachine {
        let mut vm = VirtualMachine::default();
        for _ in 0..self.segments {
            vm.add_memory_segment();
        }
        vm.load_data((0, 0).into(), &self.code).unwrap();
        for (addr, cell) in &self.data {
            vm.insert_value(*addr, cell.clone()).unwrap();
        }
        self.rewind(&mut vm);
        vm
    }

    // The first pass starts with host inputs only. The second rewinds registers,
    // keeping both decoded instructions and every cell written by the first.
    fn sample(&self, end: [usize; 4], repetitions: usize) -> [u64; 3] {
        let begin = Instant::now();
        let mut vm = self.setup();
        let loaded = Instant::now();
        for _ in 0..self.steps {
            vm.step_instruction().unwrap();
        }
        let cold = Instant::now();
        assert_eq!(regs(&vm), end);
        let warm = Instant::now();
        for _ in 0..repetitions {
            self.rewind(&mut vm);
            for _ in 0..self.steps {
                vm.step_instruction().unwrap();
            }
            assert_eq!(regs(&vm), end);
        }
        [
            (loaded - begin).as_nanos() as u64,
            (cold - loaded).as_nanos() as u64,
            warm.elapsed().as_nanos() as u64,
        ]
    }
}

fn regs(vm: &VirtualMachine) -> [usize; 4] {
    let pc = vm.get_pc();
    [pc.segment_index.try_into().unwrap(), pc.offset,
     vm.get_ap().offset, vm.get_fp().offset]
}

fn observed(case: &Value) -> Value {
    let image = Image::parse(case);
    let mut vm = image.setup();
    let mut registers = vec![regs(&vm)];
    let mut error = None;
    for step in 0..image.steps {
        if let Err(rejection) = vm.step_instruction() {
            error = Some(format!("{rejection:?}"));
            vm = image.setup();
            for _ in 0..step {
                vm.step_instruction().unwrap();
            }
            break;
        }
        registers.push(regs(&vm));
    }
    vm.compute_segments_effective_sizes();
    let mut memory = Vec::new();
    for segment in 0..image.segments {
        let mut cells = Vec::new();
        for offset in 0..vm.get_segment_used_size(segment).unwrap() {
            let addr = Relocatable::from((segment as isize, offset));
            cells.push(match vm.get_maybe(&addr) {
                Some(MaybeRelocatable::Int(f)) => json!({"felt": f.to_string()}),
                Some(MaybeRelocatable::RelocatableValue(p)) => json!({"ptr": [p.segment_index, p.offset]}),
                None => Value::Null,
            });
        }
        memory.push(cells);
    }
    let mut output = json!({"registers": registers, "memory": memory, "error": error});
    if let Some(samples) = case.get("samples") {
        assert!(error.is_none());
        let repeats = number(&case["repeats"]);
        let times: Vec<_> = (0..number(samples))
            .map(|_| image.sample(regs(&vm), repeats))
            .collect();
        output["times"] = json!(times);
    }
    output
}

fn main() -> io::Result<()> {
    let mut output = io::stdout().lock();
    for line in io::stdin().lock().lines() {
        let case = serde_json::from_str(&line?).unwrap();
        writeln!(output, "{}", observed(&case))?;
    }
    Ok(())
}
