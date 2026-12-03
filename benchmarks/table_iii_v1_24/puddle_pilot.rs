// This example builds against the pinned, unmodified Puddle checkout.
use std::{
    env, fs,
    io::{self, Write},
    path::Path,
};

use puddle_core::{
    command::{Agitate, Combine, Command, CommandRequest, Input, Output, RunStatus},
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
    waste: Port,
    sources: Vec<Port>,
    branches: Vec<Branch>,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
enum Branch {
    Output,
    Waste,
}

impl Branch {
    fn name(self) -> &'static str {
        match self {
            Self::Output => "Output",
            Self::Waste => "Waste",
        }
    }

    fn port_name(self) -> &'static str {
        match self {
            Self::Output => "output",
            Self::Waste => "waste",
        }
    }
}

fn read_number<'a>(fields: &mut impl Iterator<Item = &'a str>, name: &str) -> Result<i32, Error> {
    if fields.next() != Some(name) {
        return Err(format!("expected field {}", name).into());
    }
    Ok(fields.next().ok_or("missing value")?.parse()?)
}

fn source_name(index: usize) -> String {
    let side = if index % 2 == 0 { 'a' } else { 'b' };
    format!("source_{}_{}", index / 2, side)
}

impl Settings {
    fn read(path: &Path) -> Result<Self, Error> {
        let input = fs::read_to_string(path)?;
        let mut fields = input.split_whitespace().peekable();
        let side = read_number(&mut fields, "board")?;
        let groups = if fields.peek() == Some(&"groups") {
            read_number(&mut fields, "groups")?
        } else {
            2
        };
        let mix_cycles = read_number(&mut fields, "mix_cycles")?;
        let detect_cycles = read_number(&mut fields, "detect_cycles")?;
        if side != 16
            || !(2..=4).contains(&groups)
            || mix_cycles != 5
            || !(1..=200).contains(&detect_cycles)
        {
            return Err("expected 16x16, 2 to 4 groups, native five-cycle Puddle Mix, and Detect between 1 and 200".into());
        }
        let mut port = |name: &str| -> Result<Port, Error> {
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
        let mut sources = Vec::new();
        for index in 0..2 * groups as usize {
            sources.push(port(&source_name(index))?);
        }
        let branches: Vec<_> = fields
            .next()
            .ok_or("missing branch pattern")?
            .chars()
            .map(|branch| match branch {
                'O' => Ok(Branch::Output),
                'W' => Ok(Branch::Waste),
                _ => Err("expected O or W for each group"),
            })
            .collect::<Result<_, _>>()?;
        if branches.len() != groups as usize || fields.next().is_some() {
            return Err("expected one O/W branch per group and no trailing fields".into());
        }
        let mut ports = vec![output, waste];
        ports.extend_from_slice(&sources);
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
            waste,
            sources,
            branches,
        })
    }
}

fn board(settings: &Settings) -> Grid {
    let mut grid = Grid::rectangle(settings.side, settings.side);
    for (index, port) in settings.sources.iter().enumerate() {
        grid.get_cell_mut(port.location()).unwrap().peripheral = Some(Peripheral::Input {
            pwm_channel: 0,
            name: source_name(index),
        });
    }
    for (port, branch) in [
        (settings.output, Branch::Output),
        (settings.waste, Branch::Waste),
    ] {
        if settings.branches.contains(&branch) {
            grid.get_cell_mut(port.location()).unwrap().peripheral = Some(Peripheral::Output {
                pwm_channel: 0,
                name: branch.port_name().into(),
            });
        }
    }
    grid
}

#[derive(Debug)]
struct FixedPlacement<C> {
    native: C,
    offset: Location,
}

impl<C: Command> Command for FixedPlacement<C> {
    fn input_droplets(&self) -> Vec<DropletId> {
        self.native.input_droplets()
    }

    fn output_droplets(&self) -> Vec<DropletId> {
        self.native.output_droplets()
    }

    fn bypass(&self, view: &GridView) -> bool {
        self.native.bypass(view)
    }

    fn request(&self, view: &GridView) -> CommandRequest {
        let mut request = self.native.request(view);
        // Upstream's fixed-offset path checks spacing from placed commands,
        // but does not validate the cells against the board.
        for (relative, electrode) in request.shape.locations() {
            let target = relative + self.offset;
            assert!(
                view.grid
                    .get_cell(target)
                    .map_or(false, |cell| electrode.is_compatible(cell)),
                "invalid fixed placement cell {:?}",
                target
            );
        }
        request.offset = Some(self.offset);
        request
    }

    fn pre_run(&self, view: &mut GridSubView) {
        self.native.pre_run(view);
    }

    fn run(&mut self, view: &mut GridSubView) -> RunStatus {
        self.native.run(view)
    }

    fn finalize(&mut self, view: &GridSubView) {
        self.native.finalize(view);
    }

    fn abort(&mut self, error: PlanError) {
        self.native.abort(error);
    }
}

fn command_at<C: Command + 'static>(native: C, offset: Option<Location>) -> Box<dyn Command> {
    match offset {
        Some(offset) => Box::new(FixedPlacement { native, offset }),
        None => Box::new(native),
    }
}

// The published API has no Detect. This simulated operation keeps the droplet
// pinned at the selected location for the specified number of execution ticks.
#[derive(Debug)]
struct FixedDetect {
    input: DropletId,
    output: DropletId,
    remaining: u32,
    branch: Branch,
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
            name: format!("detect({:?}) -> {}", self.input, self.branch.name()),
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

struct MixOffsets {
    combine: Option<Location>,
    agitate: Option<Location>,
}

fn add_mix(
    graph: &mut Graph,
    a: DropletId,
    b: DropletId,
    merged: DropletId,
    mixed: DropletId,
    offsets: MixOffsets,
) -> Result<(), Error> {
    let combine = command_at(Combine::new(a, b, merged)?, offsets.combine);
    let agitate = command_at(Agitate::new(merged, mixed)?, offsets.agitate);
    graph
        .add_command(combine)
        .map_err(|error| format!("add Combine: {:?}", error))?;
    graph
        .add_command(agitate)
        .map_err(|error| format!("add Agitate: {:?}", error))?;
    Ok(())
}

const STEP_LIMIT: usize = 1000;

fn execute(graph: &mut Graph, grid: Grid) -> (Executor, usize, Result<(), String>) {
    let mut planner = Planner::new(GridView::new(grid.clone()));
    let mut executor = Executor::new(grid);
    let mut terminal_operations = 0;
    loop {
        let phase = match planner.plan(graph, &[]) {
            Ok(phase) => phase,
            Err(PlanError::SchedError(SchedError::NothingToSchedule)) => {
                return (executor, terminal_operations, Ok(()));
            }
            Err(error) => {
                let message = format!(
                    "runtime_error planning after_step={}: {:?}",
                    executor.ticks(),
                    error
                );
                return (executor, terminal_operations, Err(message));
            }
        };
        let terminals_in_phase = phase
            .planned_commands
            .iter()
            .filter(|cmd| cmd.request.name.starts_with("output("))
            .count();
        executor.run(phase, graph);
        terminal_operations += terminals_in_phase;
        if executor.ticks() > STEP_LIMIT {
            let message = format!(
                "step_limit after_step={} (checked at phase boundary)",
                executor.ticks()
            );
            return (executor, terminal_operations, Err(message));
        }
        planner.gridview = executor.gridview.clone();
    }
}

fn run() -> Result<(), Error> {
    let args: Vec<_> = env::args_os().collect();
    let (fix_combine, fix_agitate) =
        match args.len() {
            3 => (false, false),
            4 if args[3] == "near-inlets" => (true, false),
            4 if args[3] == "fixed-agitate" => (false, true),
            4 if args[3] == "both-fixed" => (true, true),
            _ => return Err(
                "usage: table_iii_pilot SCENARIO TRACE_JSON [near-inlets|fixed-agitate|both-fixed]"
                    .into(),
            ),
        };
    let settings = Settings::read(Path::new(&args[1]))?;
    let output_path = Path::new(&args[2]);
    if output_path.exists() && fs::canonicalize(output_path)? == fs::canonicalize(&args[1])? {
        return Err("input and trace must be different files".into());
    }
    if (fix_combine || fix_agitate)
        && settings.branches.as_slice() != [Branch::Output, Branch::Output]
    {
        return Err("fixed placement is available for the two-group all-Output pilot".into());
    }
    let grid = board(&settings);
    let id = |id| DropletId { id, process_id: 0 };
    let mut graph = Graph::default();
    for index in 0..settings.sources.len() {
        graph
            .add_command(Box::new(Input::new(
                source_name(index),
                1.0,
                yx(1, 1),
                id(index),
            )?))
            .map_err(|error| format!("add Input: {:?}", error))?;
    }
    let offsets = [yx(3, 3), yx(9, 9)];
    for (group, branch) in settings.branches.iter().copied().enumerate() {
        let merged = id(settings.sources.len() + 3 * group);
        let mixed = id(merged.id + 1);
        let detected = id(merged.id + 2);
        add_mix(
            &mut graph,
            id(2 * group),
            id(2 * group + 1),
            merged,
            mixed,
            MixOffsets {
                combine: if fix_combine {
                    Some(offsets[group])
                } else {
                    None
                },
                agitate: if fix_agitate {
                    Some(offsets[group])
                } else {
                    None
                },
            },
        )?;
        graph
            .add_command(Box::new(FixedDetect {
                input: mixed,
                output: detected,
                remaining: settings.detect_cycles,
                branch,
            }))
            .map_err(|error| format!("add Detect: {:?}", error))?;
        graph
            .add_command(Box::new(Output::new(branch.port_name().into(), detected)?))
            .map_err(|error| format!("add {}: {:?}", branch.name(), error))?;
    }

    let (executor, terminal_operations, status) = execute(&mut graph, grid);
    let mut output = io::BufWriter::new(fs::File::create(output_path)?);
    serde_json::to_writer_pretty(
        &mut output,
        &executor.get_logs()[..executor.ticks().min(STEP_LIMIT)],
    )?;
    output.flush()?;
    status?;
    if terminal_operations != settings.branches.len()
        || !executor.gridview.droplets.is_empty()
        || executor.get_logs().len() != executor.ticks()
    {
        return Err(
            "runtime_error: Puddle ended with remaining droplets or an incomplete trace".into(),
        );
    }
    println!(
        "Table III Puddle pilot complete, ticks={}, terminal_operations={}",
        executor.ticks(),
        terminal_operations
    );
    Ok(())
}

fn main() -> Result<(), Error> {
    run()
}
