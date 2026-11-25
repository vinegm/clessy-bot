#!/usr/bin/env python3
"""Search speed of the engine with the HCE and with a network, on the same positions.

    python3 tests/bench_eval.py ./build/clessy net.nnue --movetime 2000

For each position and each evaluation it runs `go movetime`, and reads the last
`info` line: depth, seldepth, nodes, nps. The hash is cleared between searches,
so neither run inherits the other's table. Prints one row per position and the
mean, then a CSV with --csv for the TCC tables and charts.
"""

import argparse
import statistics
import subprocess

POSITIONS = [
    ("startpos", "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1"),
    ("kiwipete", "r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1"),
    ("perft3", "8/2p5/3p4/KP5r/1R3p1k/8/4P1P1/8 w - - 0 1"),
    ("perft4", "r3k2r/Pppp1ppp/1b3nbN/nP6/BBP1P3/q4N2/Pp1P2PP/R2Q1RK1 w kq - 0 1"),
    ("perft5", "rnbq1k1r/pp1Pbppp/2p5/8/2B5/8/PPP1NnPP/RNBQK2R w KQ - 1 8"),
    ("italian", "r1bqk1nr/pppp1ppp/2n5/2b1p3/2B1P3/5N2/PPPP1PPP/RNBQK2R w KQkq - 4 4"),
    ("qgd", "rnbqkb1r/ppp2ppp/4pn2/3p4/2PP4/2N5/PP2PPPP/R1BQKBNR w KQkq - 2 4"),
    ("sicilian", "r1bqkb1r/pp2pppp/2np1n2/8/3NP3/2N5/PPP2PPP/R1BQKB1R w KQkq - 2 6"),
    ("middlegame", "r2q1rk1/pp2bppp/2n1pn2/3p4/3P4/2NBPN2/PP3PPP/R2Q1RK1 w - - 0 10"),
    ("black-to-move", "r1bq1rk1/ppp2ppp/2np1n2/2b1p3/2B1P3/2NP1N2/PPP2PPP/R1BQ1RK1 b - - 1 7"),
    ("rook-endgame", "8/5pk1/6p1/8/3R4/6P1/r4PK1/8 w - - 0 40"),
    ("pawn-endgame", "8/8/4k3/3p4/3P4/4K3/8/8 w - - 0 50"),
]


def search(engine, fen, movetime, eval_file):
    commands = ["uci"]
    if eval_file:
        commands.append(f"setoption name EvalFile value {eval_file}")
    commands += ["isready", "ucinewgame", f"position fen {fen}", f"go movetime {movetime}"]
    proc = subprocess.Popen(
        [engine], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True, bufsize=1
    )
    proc.stdin.write("\n".join(commands) + "\n")
    proc.stdin.flush()

    last = {}
    for line in proc.stdout:
        tokens = line.split()
        if tokens and tokens[0] == "info" and "nps" in tokens:
            fields = {}
            for key in ("depth", "seldepth", "nodes", "nps"):
                if key in tokens:
                    fields[key] = int(tokens[tokens.index(key) + 1])
            last = fields
        if tokens and tokens[0] == "bestmove":
            break
    proc.stdin.write("quit\n")
    proc.stdin.flush()
    proc.wait()
    return last


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("engine")
    parser.add_argument("network")
    parser.add_argument("--movetime", type=int, default=2000)
    parser.add_argument("--csv", action="store_true")
    args = parser.parse_args()

    rows = []
    for name, fen in POSITIONS:
        hce = search(args.engine, fen, args.movetime, None)
        nnue = search(args.engine, fen, args.movetime, args.network)
        rows.append((name, hce, nnue))

    if args.csv:
        print("position,hce_depth,hce_seldepth,hce_nodes,hce_nps,"
              "nnue_depth,nnue_seldepth,nnue_nodes,nnue_nps")
        for name, h, n in rows:
            print(",".join([name] + [str(r.get(k, "")) for r in (h, n)
                                     for k in ("depth", "seldepth", "nodes", "nps")]))
        return

    print(f"{'position':<14} {'HCE depth':>9} {'HCE nps':>10} {'NNUE depth':>10} {'NNUE nps':>10}")
    for name, h, n in rows:
        print(f"{name:<14} {h['depth']:>9} {h['nps']:>10} {n['depth']:>10} {n['nps']:>10}")
    print(
        f"{'mean':<14} {statistics.mean(h['depth'] for _, h, _ in rows):>9.1f} "
        f"{statistics.mean(h['nps'] for _, h, _ in rows):>10.0f} "
        f"{statistics.mean(n['depth'] for _, _, n in rows):>10.1f} "
        f"{statistics.mean(n['nps'] for _, _, n in rows):>10.0f}"
    )


if __name__ == "__main__":
    main()
