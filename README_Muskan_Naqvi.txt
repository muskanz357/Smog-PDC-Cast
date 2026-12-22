SmogCast Phase 1 - package for Muskan Naqvi (S2023266142)
CC425 Parallel and Distributed Computing

YOUR PART TO EXPLAIN: Step 1 - Problem Analysis (2 marks)
Main document: 01_Problem_Analysis.pdf  (read all three PDFs, sir can ask anyone anything)

WHAT IT COVERS: the problem, stakeholders, requirements R1-R7 and conflicts, acceptance criteria AC1-AC8, assumptions A1-A9, trade-offs.
TERMS
  Stakeholder: anyone who uses or is affected by the forecast (air-quality cell, schools, hospitals, public, computing centre).
  Acceptance criteria: pass/fail tests for "done"; AC1 = full run within 54 min (60 min minus 10% margin).
  Assumptions: things the instructor did not give: cell size = 120 km / N, emission per hour / 3600, decay 2e-5 /s, zero-gradient edges, temperature and humidity unused.
  Ensemble: many runs with slightly different winds. Exceedance probability: share of members above 150 or 250 ug/m3.
  Dataset: instructor's synthetic data, sizes 64/256/512/1024; winds reach 3.4 m/s, above the 3 m/s in the brief.
ONE LINE: "We wrote what is needed, listed what the data does not give, and wrote down what we assumed."

HOW TO RUN (PowerShell, inside the 03_Serial_Baseline folder, where serial.cpp is)
  g++ -O2 -std=c++14 -ffp-contract=off -Wall -Wextra serial.cpp -o serial
  .\serial.exe --selftest
  .\serial.exe --data SmogCast_Dataset --members 16 --out out_data
  powershell -ExecutionPolicy Bypass -File .\run_with_instructor_data.ps1
Use mains power and best-performance mode. Expect about 0.9 s total. Hash on the group laptop: dcbc3cd4876a0128.

SHARED FACTS (all three members)
  1. Work was prepared with Claude's help; tell sir and keep the README AI-disclosure section accurate.
  2. Only 64x64 was timed on the laptop; other sizes are model estimates.
  3. Cell size, boundaries, thresholds, decay and district mask are our assumptions; ask sir to confirm.
  4. Only the serial version exists; OpenMP, MPI and CUDA come in Phase 2 and 3.
  5. Dataset run: 64x64 cells (~1.9 km), 48 h, 16 members, 720 steps, minimum total 0.872 s.

NOTE: this sheet says what you should be able to explain. It is not a record of who wrote what; keep your own contribution log honest.
