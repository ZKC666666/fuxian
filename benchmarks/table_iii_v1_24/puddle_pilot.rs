// This example builds against the pinned, unmodified Puddle checkout.
use std::{
    env, fs,
    io::{self, Write},
    path::Path,
};

use puddle_core::{
    command::{Command, CommandRequest, Input, Output, RunStatus},
    grid::{gridview::GridSubView, location::yx, DropletId, Grid, GridView, Location, Peripheral},
    plan::{graph::Graph, sched::SchedError, PlanError, Planner},
    prelude::Executor,
};
type Error = Box<dyn std::error::Error>;

#[derive(Debug, Clone, Copy)]
struct Port {
    x: i32,
    y: i32,
}

impl Port {
    fn location(self) -> Location {
        yx(self.y, self.x)
    }
}

struct Settings {
    side: usize,
    detect_cycles: u32,
    output: Port,
    sources: [Port; 4],
}

impl Settings {
    fn read(path: &Path) -> Result<Self, Error> {
        let input = fs::read_to_string(path)?;
        let mut fields = input.split_whitespace();
        let mut number = |name: &str| -> Result<i32, Error> {
            if fields.next() != Some(name) {
                return Err(format!("expected field {}", name).into());
            }
            Ok(fields.next().ok_or("missing value")?.parse()?)
        };
        let side = number("board")?;
        let mix_cycles = number("mix_cycles")?;
        let detect_cycles = number("detect_cycles")?;
        if side != 16 || mix_cycles != 5 || !(1..=200).contains(&detect_cycles) {
            return Err("expected 16x16 and native five-cycle Puddle Mix".into());
        }
        let mut port = |name| -> Result<Port, Error> {
            if fields.next() != Some(name) {
                return Err(format!("expected port {}", name).into());
            }
            let x: i32 = fields.next().ok_or("missing port x")?.parse()?;
            let y: i32 = fields.next().ok_or("missing port y")?.parse()?;
            let edge = side - 1;
            if !(0..=edge).contains(&x)
                || !(0..=edge).contains(&y)
                || (x != 0 && x != edge && y != 0 && y != edge)
            {
                return Err(format!("invalid board port {}", name).into());
            }
            Ok(Port { x, y })
        };
        let output = port("output")?;
        let waste = port("waste")?;
        let sources = [
            port("source_0_a")?,
            port("source_0_b")?,
            port("source_1_a")?,
            port("source_1_b")?,
        ];
        if fields.next() != Some("OO") || fields.next().is_some() {
            return Err("expected exactly two Output branches".into());
        }
        let ports = [
            output, waste, sources[0], sources[1], sources[2], sources[3],
        ];
        for (index, a) in ports.iter().enumerate() {
            for b in &ports[..index] {
                if (a.x - b.x).abs().max((a.y - b.y).abs()) < 2 {
                    return Err("ports violate minimum separation".into());
                }
            }
        }
        Ok(Self {
            side: side as usize,
            detect_cycles: detect_cycles as u32,
            output,
            sources,
        })
    }
}

const SOURCES: [&str; 4] = ["source_0_a", "source_0_b", "source_1_a", "source_1_b"];

fn board(settings: &Settings) -> Grid {
    let mut grid = Grid::rectangle(settings.side, settings.side);
    for (port, name) in settings.sources.iter().zip(SOURCES.iter()) {
        grid.get_cell_mut(port.location()).unwrap().peripheral = Some(Peripheral::Input {
            pwm_channel: 0,
            name: (*name).into(),
        });
    }
    grid.get_cell_mut(settings.output.location())
        .unwrap()
        .peripheral = Some(Peripheral::Output {
        pwm_channel: 0,
        name: "output".into(),
    });
    grid
}

// The published API has no Detect. This simulated operation keeps the droplet
// pinned at the selected location for the specified number of execution ticks.
#[derive(Debug)]
struct FixedDetect {
    input: DropletId,
    output: DropletId,
    remaining: u32,
}

impl Command for FixedDetect {
    fn input_droplets(&self) -> Vec<DropletId> {
        vec![self.input]
    }

    fn output_droplets(&self) -> Vec<DropletId> {
        vec![self.output]
    }

    fn request(&self, _view: &GridView) -> CommandRequest {
        CommandRequest {
            name: format!("detect({:?}) -> Output", self.input),
            shape: Grid::rectangle(3, 3),
            input_locations: vec![yx(1, 1)],
            offset: None,
        }
    }

    fn run(&mut self, view: &mut GridSubView) -> RunStatus {
        self.remaining -= 1;
        if self.remaining > 0 {
            return RunStatus::KeepGoing;
        }
        let mut droplet = view.remove(&self.input);
        droplet.id = self.output;
        view.insert(droplet);
        RunStatus::Done
    }
}

fn add_mix(
    graph: &mut Graph,
    a: DropletId,
    b: DropletId,
    merged: DropletId,
    mixed: DropletId,
) -> Result<(), Error> {
    graph
        .add_command(Box::new(puddle_core::command::Combine::new(a, b, merged)?))
        .map_err(|error| format!("add Combine: {:?}", error))?;
    graph
        .add_command(Box::new(puddle_core::command::Agitate::new(merged, mixed)?))
        .map_err(|error| format!("add Agitate: {:?}", error))?;
    Ok(())
}

fn run() -> Result<(), Error> {
    let args: Vec<_> = env::args_os().collect();
    if args.len() != 3 {
        return Err("usage: table_iii_pilot SCENARIO TRACE_JSON".into());
    }
    let settings = Settings::read(Path::new(&args[1]))?;
    let grid = board(&settings);
    let id = |id| DropletId { id, process_id: 0 };
    let mut graph = Graph::default();
    for (index, name) in SOURCES.iter().enumerate() {
        graph
            .add_command(Box::new(Input::new(
                (*name).into(),
                1.0,
                yx(1, 1),
                id(index),
            )?))
            .map_err(|error| format!("add Input: {:?}", error))?;
    }
    for group in 0..2 {
        let merged = id(4 + 3 * group);
        let mixed = id(5 + 3 * group);
        let detected = id(6 + 3 * group);
        add_mix(&mut graph, id(2 * group), id(2 * group + 1), merged, mixed)?;
        graph
            .add_command(Box::new(FixedDetect {
                input: mixed,
                output: detected,
                remaining: settings.detect_cycles,
            }))
            .map_err(|error| format!("add Detect: {:?}", error))?;
        graph
            .add_command(Box::new(Output::new("output".into(), detected)?))
            .map_err(|error| format!("add Output: {:?}", error))?;
    }

    let mut planner = Planner::new(GridView::new(grid.clone()));
    let mut executor = Executor::new(grid);
    let mut output_commands = 0;
    loop {
        let phase = match planner.plan(&graph, &[]) {
            Ok(phase) => phase,
            Err(PlanError::SchedError(SchedError::NothingToSchedule)) => break,
            Err(error) => return Err(format!("Puddle planning error: {:?}", error).into()),
        };
        output_commands += phase
            .planned_commands
            .iter()
            .filter(|cmd| cmd.request.name.starts_with("output("))
            .count();
        executor.run(phase, &mut graph);
        planner.gridview = executor.gridview.clone();
    }
    if output_commands != 2
        || !executor.gridview.droplets.is_empty()
        || executor.get_logs().len() != executor.ticks()
    {
        return Err("Puddle did not complete both outputs or changed the trace length".into());
    }
    let output_path = Path::new(&args[2]);
    if output_path.exists() && fs::canonicalize(output_path)? == fs::canonicalize(&args[1])? {
        return Err("input and trace must be different files".into());
    }
    let mut output = io::BufWriter::new(fs::File::create(output_path)?);
    serde_json::to_writer_pretty(&mut output, executor.get_logs())?;
    output.flush()?;
    println!(
        "Table III Puddle pilot complete, ticks={}, outputs={}",
        executor.ticks(),
        output_commands
    );
    Ok(())
}

fn main() -> Result<(), Error> {
    run()
}
