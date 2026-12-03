//! Table III variable-length driver for the pinned Puddle core.
use std::{
    env, fs,
    io::{BufWriter, Write},
    path::Path,
};

use puddle_core::{
    command::{Agitate, Combine, Command, CommandRequest, Input, Output, RunStatus},
    grid::{gridview::GridSubView, location::yx, DropletId, Grid, GridView, Location, Peripheral},
    plan::{graph::Graph, sched::SchedError, PlanError, Planner},
    prelude::Executor,
};
use serde_json::{json, Value};

type Error = Box<dyn std::error::Error>;
const STEP_LIMIT: usize = 1000;

struct Fixture {
    side: usize,
    detect_steps: usize,
    inputs: Vec<Location>,
    waste: Location,
    outcomes: Vec<bool>,
}

fn source_name(index: usize) -> String {
    let side = if index % 2 == 0 { 'a' } else { 'b' };
    format!("dispense_{}_{}", side, index / 2)
}

impl Fixture {
    fn read(path: &Path) -> Result<Self, Error> {
        let input = fs::read_to_string(path)?;
        let mut fields = input.split_whitespace();
        let mut number = |name| -> Result<usize, Error> {
            if fields.next() != Some(name) {
                return Err(format!("expected field {}", name).into());
            }
            Ok(fields.next().ok_or("missing number")?.parse()?)
        };
        let side = number("board")?;
        let samples = number("samples")?;
        let controls = number("controls")?;
        let conditions = number("conditions")?;
        let detect_steps = number("detect_cycles")?;
        let mix_steps = number("mix_cycles")?;
        if side != 30
            || !matches!(
                (samples, controls, conditions),
                (2, 1, 1) | (3, 1, 1) | (1, 1, 2)
            )
            || !(1..=200).contains(&detect_steps)
            || mix_steps != 5
        {
            return Err("unsupported Table III configuration or operation cycles".into());
        }
        let sites = (samples + controls) * conditions;
        let mut used: Vec<(Location, bool)> = Vec::new();
        let mut port = |name: &str, shared_reagent: bool| -> Result<Location, Error> {
            if fields.next() != Some(name) {
                return Err(format!("expected port {}", name).into());
            }
            let x: i32 = fields.next().ok_or("missing x")?.parse()?;
            let y: i32 = fields.next().ok_or("missing y")?.parse()?;
            let edge = side as i32 - 1;
            if !(0..=edge).contains(&x)
                || !(0..=edge).contains(&y)
                || x != 0 && x != edge && y != 0 && y != edge
                || used.iter().any(|(p, old_shared)| {
                    let distance = (p.x - x).abs().max((p.y - y).abs());
                    distance < 2 && !(distance == 0 && shared_reagent && *old_shared)
                })
            {
                return Err(format!("invalid port {}", name).into());
            }
            let location = yx(y, x);
            used.push((location, shared_reagent));
            Ok(location)
        };
        let waste = port("waste", false)?;
        let mut inputs = Vec::new();
        for index in 0..2 * sites {
            inputs.push(port(&source_name(index), conditions > 1 && index % 2 == 1)?);
        }
        if fields.next() != Some("outcomes") {
            return Err("expected outcomes".into());
        }
        let outcomes = fields
            .next()
            .ok_or("missing P/F outcomes")?
            .chars()
            .map(|item| match item {
                'P' => Ok(true),
                'F' => Ok(false),
                _ => Err("expected P/F outcomes"),
            })
            .collect::<Result<Vec<_>, _>>()?;
        if outcomes.len() != sites || fields.next().is_some() {
            return Err("expected one first-check outcome per site".into());
        }
        Ok(Self {
            side,
            detect_steps,
            inputs,
            waste,
            outcomes,
        })
    }

    fn grid(&self) -> Grid {
        let mut grid = Grid::rectangle(self.side, self.side);
        for (index, position) in self.inputs.iter().copied().enumerate() {
            grid.get_cell_mut(position).unwrap().peripheral = Some(Peripheral::Input {
                pwm_channel: 0,
                name: self.port_name(index),
            });
        }
        grid.get_cell_mut(self.waste).unwrap().peripheral = Some(Peripheral::Output {
            pwm_channel: 0,
            name: "waste".into(),
        });
        grid
    }

    fn port_name(&self, index: usize) -> String {
        source_name(
            self.inputs
                .iter()
                .position(|point| *point == self.inputs[index])
                .unwrap(),
        )
    }
}

#[derive(Debug)]
struct PairCheck {
    site: usize,
    attempt: usize,
    passing: bool,
    inputs: [DropletId; 2],
    outputs: [DropletId; 2],
    remaining: usize,
}

impl Command for PairCheck {
    fn input_droplets(&self) -> Vec<DropletId> {
        self.inputs.to_vec()
    }
    fn output_droplets(&self) -> Vec<DropletId> {
        self.outputs.to_vec()
    }

    fn request(&self, _: &GridView) -> CommandRequest {
        let label = if self.passing { "P" } else { "F" };
        CommandRequest {
            name: format!(
                "pair_check(site={},attempt={},result={})",
                self.site + 1,
                self.attempt,
                label
            ),
            shape: Grid::rectangle(3, 3),
            input_locations: vec![yx(1, 0), yx(1, 2)],
            offset: None,
        }
    }

    fn run(&mut self, view: &mut GridSubView) -> RunStatus {
        self.remaining -= 1;
        if self.remaining > 0 {
            return RunStatus::KeepGoing;
        }
        for (input, output) in self.inputs.iter().zip(self.outputs.iter()) {
            let mut droplet = view.remove(input);
            droplet.id = *output;
            view.insert(droplet);
        }
        RunStatus::Done
    }
}

struct Ids(usize);

impl Ids {
    fn take(&mut self) -> DropletId {
        let id = DropletId {
            id: self.0,
            process_id: 0,
        };
        self.0 += 1;
        id
    }

    fn pair(&mut self) -> [DropletId; 2] {
        [self.take(), self.take()]
    }
}

enum Stage {
    Checking {
        attempt: usize,
        passing: bool,
        checked: [DropletId; 2],
    },
    Discarding([DropletId; 2]),
    Accepted([DropletId; 2]),
}

fn add(graph: &mut Graph, command: impl Command + 'static) -> Result<(), Error> {
    graph
        .add_command(Box::new(command))
        .map_err(|error| format!("add Puddle command: {:?}", error))?;
    Ok(())
}

fn prepare(
    graph: &mut Graph,
    ids: &mut Ids,
    fixture: &Fixture,
    site: usize,
    attempt: usize,
) -> Result<Stage, Error> {
    let inputs = ids.pair();
    let checked = ids.pair();
    let passing = attempt > 1 || fixture.outcomes[site];
    for (side, output) in inputs.iter().copied().enumerate() {
        add(
            graph,
            Input::new(fixture.port_name(2 * site + side), 1.0, yx(1, 1), output)?,
        )?;
    }
    add(
        graph,
        PairCheck {
            site,
            attempt,
            passing,
            inputs,
            outputs: checked,
            remaining: fixture.detect_steps,
        },
    )?;
    Ok(Stage::Checking {
        attempt,
        passing,
        checked,
    })
}

fn advance_sites(
    graph: &mut Graph,
    executor: &Executor,
    ids: &mut Ids,
    fixture: &Fixture,
    stages: &mut [Stage],
    events: &mut Vec<Value>,
) -> Result<(), Error> {
    let step = executor.ticks();
    let droplets = &executor.gridview.droplets;
    for (site, stage) in stages.iter_mut().enumerate() {
        match *stage {
            Stage::Checking {
                attempt,
                passing,
                checked,
            } if checked.iter().all(|id| droplets.contains_key(id)) => {
                events.push(
                    json!({"event":"check", "site":site+1, "attempt":attempt, "step":step,
                                   "result":if passing {"P"} else {"F"}, "droplets":checked}),
                );
                if passing {
                    *stage = Stage::Accepted(checked);
                } else {
                    for id in checked {
                        add(graph, Output::new("waste".into(), id)?)?;
                    }
                    *stage = Stage::Discarding(checked);
                }
            }
            Stage::Discarding(rejected) if rejected.iter().all(|id| !droplets.contains_key(id)) => {
                events.push(
                    json!({"event":"waste_done", "site":site+1, "step":step, "droplets":rejected}),
                );
                *stage = prepare(graph, ids, fixture, site, 2)?;
                events.push(json!({"event":"retry_ready", "site":site+1, "step":step}));
            }
            _ => (),
        }
    }
    Ok(())
}

fn queue_final_mix(
    graph: &mut Graph,
    ids: &mut Ids,
    stages: &[Stage],
) -> Result<Vec<DropletId>, Error> {
    let mut products = Vec::new();
    for stage in stages {
        let Stage::Accepted([a, b]) = *stage else {
            return Err("final Mix reached before all checks passed".into());
        };
        let merged = ids.take();
        let mixed = ids.take();
        add(graph, Combine::new(a, b, merged)?)?;
        add(graph, Agitate::new(merged, mixed)?)?;
        products.push(mixed);
    }
    Ok(products)
}

fn simulate(
    fixture: &Fixture,
    executor: &mut Executor,
    events: &mut Vec<Value>,
) -> Result<(), Error> {
    let mut graph = Graph::default();
    let mut ids = Ids(0);
    let mut stages = (0..fixture.outcomes.len())
        .map(|site| prepare(&mut graph, &mut ids, fixture, site, 1))
        .collect::<Result<Vec<_>, _>>()?;
    let mut planner = Planner::new(executor.gridview.clone());
    let mut products = Vec::new();
    loop {
        let phase = match planner.plan(&graph, &[]) {
            Ok(phase) => phase,
            Err(PlanError::SchedError(SchedError::NothingToSchedule)) => break,
            Err(error) => {
                return Err(format!(
                    "runtime_error planning after_step={}: {:?}",
                    executor.ticks(),
                    error
                )
                .into())
            }
        };
        executor.run(phase, &mut graph);
        if executor.ticks() > STEP_LIMIT {
            return Err(format!("step_limit after_step={}", executor.ticks()).into());
        }
        advance_sites(&mut graph, executor, &mut ids, fixture, &mut stages, events)?;
        if products.is_empty() && stages.iter().all(|s| matches!(s, Stage::Accepted(_))) {
            products = queue_final_mix(&mut graph, &mut ids, &stages)?;
            events.push(
                json!({"event":"all_accepted", "step":executor.ticks(), "products":products}),
            );
        }
        planner.gridview = executor.gridview.clone();
    }
    let finished = &executor.gridview.droplets;
    if products.len() != fixture.outcomes.len()
        || finished.len() != products.len()
        || !products.iter().all(|id| finished.contains_key(id))
    {
        return Err(format!(
            "runtime_error lifecycle after_step={}: final products are incomplete",
            executor.ticks()
        )
        .into());
    }
    Ok(())
}

fn main() -> Result<(), Error> {
    let args: Vec<_> = env::args_os().collect();
    if args.len() != 3 {
        return Err("usage: table_iii_screening INPUT TRACE_JSON".into());
    }
    let input = Path::new(&args[1]);
    let output = Path::new(&args[2]);
    let fixture = Fixture::read(input)?;
    if output.exists() && fs::canonicalize(output)? == fs::canonicalize(input)? {
        return Err("input and trace must be different files".into());
    }
    let mut executor = Executor::new(fixture.grid());
    let mut events = Vec::new();
    let status = simulate(&fixture, &mut executor, &mut events);
    let mut writer = BufWriter::new(fs::File::create(output)?);
    let steps = executor.get_logs();
    serde_json::to_writer_pretty(
        &mut writer,
        &json!({"frames": &steps[..steps.len().min(STEP_LIMIT)], "events":events}),
    )?;
    writer.flush()?;
    status?;
    println!(
        "Table III Puddle variable-length complete, ticks={}, mixed={}",
        executor.ticks(),
        fixture.outcomes.len()
    );
    Ok(())
}
