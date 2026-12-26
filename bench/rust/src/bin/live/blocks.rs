//! Drive a Perseverance cairo-vm as its Blockifier does for a Cairo 1 call:
//! a fresh runner over the class's shared program, hints bound to the class
//! and run_until_pc with its metered regions.
use super::*;
use cairo_vm::any_box;
use cairo_vm::hint_processor::hint_processor_definition::HintProcessorLogic;
use cairo_vm::serde::deserialize_program::{
    ApTracking, FlowTrackingData, HintParams, ReferenceManager,
};
use cairo_vm::types::exec_scope::ExecutionScopes;
use cairo_vm::vm::errors::hint_errors::HintError;
use cairo_vm::vm::runners::cairo_runner::ResourceTracker;
use std::any::Any;
use std::collections::HashMap;

/// One hint per PC, whose code is the PC in decimal.
pub(super) fn program(words: &[Cell], hints: &[Vec<Hint>]) -> Program {
    let bound = (0..hints.len())
        .filter(|pc| !hints[*pc].is_empty())
        .map(|pc| {
            let hint = HintParams {
                code: pc.to_string(),
                accessible_scopes: vec![],
                flow_tracking_data: FlowTrackingData {
                    ap_tracking: ApTracking::default(),
                    reference_ids: HashMap::new(),
                },
            };
            (pc, vec![hint])
        })
        .collect();
    Program::new(
        vec![],
        words.to_vec(),
        None,
        bound,
        ReferenceManager { references: vec![] },
        HashMap::new(),
        vec![],
        None,
    )
    .unwrap()
}

pub(super) struct Processor<T>(pub(super) T);

pub(super) trait Apply {
    fn apply(&mut self, vm: &mut Vm, code: &str);
}

impl Apply for Host<'_> {
    fn apply(&mut self, vm: &mut Vm, code: &str) {
        let pc: usize = code.parse().unwrap();
        let hints = self.image.hints.clone();
        for hint in &hints[pc] {
            hint.apply(vm, self);
        }
    }
}

impl<T: Apply> HintProcessorLogic for Processor<T> {
    fn supports_direct_node_hints(&self, _program: &Program) -> bool {
        true
    }
    fn execute_direct_node_hint(
        &mut self,
        vm: &mut Vm,
        _scopes: &mut ExecutionScopes,
        code: &str,
    ) -> Result<(), HintError> {
        self.0.apply(vm, code);
        Ok(())
    }
    fn execute_hint(
        &mut self,
        vm: &mut Vm,
        _scopes: &mut ExecutionScopes,
        data: &Box<dyn Any>,
    ) -> Result<(), HintError> {
        self.0.apply(vm, data.downcast_ref::<String>().unwrap());
        Ok(())
    }
    fn compile_hint(
        &self,
        code: &str,
        _ap: &ApTracking,
        _ids: &HashMap<String, usize>,
        _refs: &[cairo_vm::hint_processor::hint_processor_definition::HintReference],
        _scopes: &[String],
        _constants: std::sync::Arc<HashMap<String, Felt>>,
    ) -> Result<Box<dyn Any>, cairo_vm::vm::errors::vm_errors::VirtualMachineError> {
        Ok(any_box!(code.to_string()))
    }
}

impl<T> ResourceTracker for Processor<T> {}

impl Image {
    pub(super) fn runner(
        &self,
        program: &Program,
        reuse: Option<cairo_vm::vm::runners::builtin_runner::PedersenReuseHandle>,
    ) -> CairoRunner {
        let config = Cairo0RunConfig::default().run_config().unwrap();
        let mut runner = CairoRunner::new(program, &config);
        if self.builtins.contains(&BuiltinName::pedersen) {
            runner.vm.set_pedersen_reuse(reuse);
        }
        runner
            .initialize_function_runner_cairo_1(&self.builtins)
            .unwrap();
        for builtin in &runner.vm.builtin_runners {
            builtin.add_validation_rule(&mut runner.vm.segments.memory);
        }
        while runner.vm.segments.num_segments() <= self.stop.segment_index as usize {
            runner.vm.add_memory_segment();
        }
        assert!(runner.share_program_data());
        let end = self.program.len() - 1;
        put(&mut runner.vm, (0, end).into(), self.program[end].clone());
        runner
    }

    pub(super) fn blocks(
        &self,
        runner: &mut CairoRunner,
        chain: &mut routes::Chain,
    ) -> ResultFrame {
        let host = Host {
            image: self,
            chain: Some(chain),
            system: self.system,
            constant: None,
            point: 0,
            writes: vec![],
            events: vec![],
        };
        self.begin(&mut runner.vm);
        let before = runner.vm.get_current_step();
        let mut processor = Processor(host);
        runner.run_until_pc(self.stop, &mut processor).unwrap();
        let steps = runner.vm.get_current_step() - before;
        self.finish(&mut runner.vm, processor.0, steps, vec![])
    }
}
