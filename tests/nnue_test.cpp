// NNUE validation and evaluation timing, built only with -DCLESSY_TESTS=ON
//
//   ./build/nnue_test <network.nnue> [games] [seed]
//
// Plays random legal games and checks, at every ply:
//   1. the incrementally updated accumulator gives the same evaluation as a full
//      refresh from the board, on the way down and again on the way back up (undo)
//   2. the position and its colour-flipped mirror get the same evaluation, since
//      the network always scores from the side to move
// Then times the HCE (Eval::evaluate before a network is loaded), the NNUE evaluation after an
// incremental update and after a full refresh over the positions it visited. Exits non-zero on any
// mismatch, so it can gate a change to nnue.cpp or position.cpp

#include "eval.hpp"
#include "move_gen.hpp"
#include "nnue.hpp"
#include "position.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <random>
#include <sstream>
#include <string>
#include <vector>

namespace {

// NOTE: flips ranks and swaps colours, so the side to move sees the same board
std::string mirror_fen(const std::string &fen) {
  std::istringstream in(fen);
  std::string board, side, castling, en_passant, halfmove = "0", fullmove = "1";
  in >> board >> side >> castling >> en_passant >> halfmove >> fullmove;

  std::vector<std::string> ranks;
  std::stringstream ranks_in(board);
  for (std::string rank; std::getline(ranks_in, rank, '/');)
    ranks.push_back(rank);
  std::reverse(ranks.begin(), ranks.end());

  auto swap_case = [](char c) {
    if (std::isupper(static_cast<unsigned char>(c))) return static_cast<char>(std::tolower(c));
    return static_cast<char>(std::toupper(c));
  };

  std::string mirrored_board;
  for (size_t i = 0; i < ranks.size(); i++) {
    if (i > 0) mirrored_board += '/';
    for (char c : ranks[i])
      mirrored_board += swap_case(c);
  }

  std::string mirrored_castling;
  if (castling == "-") {
    mirrored_castling = "-";
  } else {
    for (char c : std::string("KQkq")) {
      if (castling.find(swap_case(c)) != std::string::npos) mirrored_castling += c;
    }
  }

  std::string mirrored_en_passant = en_passant;
  if (en_passant != "-") mirrored_en_passant[1] = en_passant[1] == '3' ? '6' : '3';

  return mirrored_board + (side == "w" ? " b " : " w ") + mirrored_castling + " "
         + mirrored_en_passant + " " + halfmove + " " + fullmove;
}

int refreshed_eval(const Position &pos) {
  pos.accumulators().reset();
  return NNUE::evaluate(pos);
}

struct Counters {
  long checked = 0;
  long mismatches = 0;
};

void check(Counters &counters, const char *what, const Position &pos, int expected, int got) {
  counters.checked++;
  if (expected == got) return;

  counters.mismatches++;
  if (counters.mismatches <= 10) {
    std::printf("MISMATCH %s: %d vs %d at %s\n", what, expected, got, pos.fen().c_str());
  }
}

} // namespace

int main(int argc, char **argv) {
  if (argc < 2) {
    std::printf("usage: %s <network.nnue> [games] [seed]\n", argv[0]);
    return 2;
  }

  int games = argc > 2 ? std::stoi(argv[2]) : 200;
  uint64_t seed = argc > 3 ? std::stoull(argv[3]) : 1;

  using clock = std::chrono::steady_clock;
  const int repeats = 20;
  volatile long sink = 0;

  // NOTE: the timing set is sampled from its own random games, before the network
  // loads, so Eval::evaluate still runs the hand-crafted evaluation
  std::vector<Position> positions;
  {
    std::mt19937_64 sample_rng(seed ^ 0x9e3779b97f4a7c15ULL);
    for (int game = 0; game < 100; game++) {
      Position pos("rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1");
      for (int ply = 0; ply < 160; ply++) {
        MoveList moves = MoveGenerator::generate_legal_moves(pos);
        if (moves.size() == 0) break;
        pos.make_move(moves[static_cast<int>(sample_rng() % moves.size())]);
        if (ply % 4 == 0) positions.emplace_back(pos.fen());
      }
    }
  }

  auto time_ns = [&](auto &&body) {
    auto begin = clock::now();
    long calls = 0;
    for (int r = 0; r < repeats; r++) {
      for (auto &pos : positions) {
        sink += body(pos);
        calls++;
      }
    }
    double ns = std::chrono::duration<double, std::nano>(clock::now() - begin).count();
    return ns / static_cast<double>(calls);
  };

  double hce_ns = time_ns([](Position &pos) { return Eval::evaluate(pos); });

  if (!NNUE::load(argv[1])) {
    std::printf("failed to load %s\n", argv[1]);
    return 2;
  }

  std::mt19937_64 rng(seed);
  const std::string start = "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1";

  Counters incremental, undo, symmetry;
  long plies = 0;

  for (int game = 0; game < games; game++) {
    Position pos(start);
    std::vector<int> evals;

    for (int ply = 0; ply < 300; ply++) {
      MoveList moves = MoveGenerator::generate_legal_moves(pos);
      if (moves.size() == 0) break;

      Move move = moves[static_cast<int>(rng() % moves.size())];
      pos.make_move(move);
      plies++;

      int incremental_eval = NNUE::evaluate(pos);
      evals.push_back(incremental_eval);

      Position fresh(pos.fen());
      check(incremental, "incremental vs refresh", pos, NNUE::evaluate(fresh), incremental_eval);

      Position mirrored(mirror_fen(pos.fen()));
      check(symmetry, "mirror", pos, incremental_eval, NNUE::evaluate(mirrored));
    }

    // NOTE: walking back exercises the pop path, the accumulators below must be intact
    for (size_t i = evals.size(); i-- > 1;) {
      pos.undo_move();
      Position fresh(pos.fen());
      check(undo, "after undo", pos, NNUE::evaluate(fresh), NNUE::evaluate(pos));
    }
  }

  std::printf("games %d, plies %ld\n", games, plies);
  std::printf(
      "incremental vs refresh: %ld checked, %ld mismatches\n",
      incremental.checked,
      incremental.mismatches
  );
  std::printf(
      "after undo:             %ld checked, %ld mismatches\n",
      undo.checked,
      undo.mismatches
  );
  std::printf(
      "colour mirror:          %ld checked, %ld mismatches\n",
      symmetry.checked,
      symmetry.mismatches
  );

  double refresh_ns = time_ns([](Position &pos) { return refreshed_eval(pos); });

  // NOTE: make/undo alone is subtracted out, what is left is the update plus the output layer
  auto make_undo = [&](bool evaluate) {
    return time_ns([evaluate](Position &pos) {
      MoveList moves = MoveGenerator::generate_legal_moves(pos);
      long total = 0;
      NNUE::evaluate(pos);
      for (int i = 0; i < moves.size(); i++) {
        pos.make_move(moves[i]);
        if (evaluate) total += NNUE::evaluate(pos);
        pos.undo_move();
      }
      return total + moves.size();
    });
  };
  long children = 0;
  for (const auto &pos : positions)
    children += MoveGenerator::generate_legal_moves(pos).size();
  double per_parent = static_cast<double>(children) / static_cast<double>(positions.size());
  double incremental_ns = (make_undo(true) - make_undo(false)) / per_parent;

  std::printf("timing over %zu positions x %d repeats\n", positions.size(), repeats);
  std::printf("  hce evaluate:          %8.1f ns\n", hce_ns);
  std::printf("  nnue incremental:      %8.1f ns\n", incremental_ns);
  std::printf("  nnue full refresh:     %8.1f ns\n", refresh_ns);

  bool ok = incremental.mismatches == 0 && undo.mismatches == 0 && symmetry.mismatches == 0;
  std::printf("%s\n", ok ? "OK" : "FAILED");
  return ok ? 0 : 1;
}
