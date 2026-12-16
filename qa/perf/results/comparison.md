# Combined before and after timings

All times are median wall milliseconds. Each cell uses three fresh processes. Speedup divides the Phase 1 median by the combined median. Negative reductions indicate slower measurements. [CPU times, p95, move tails and assertions](wave2.csv) accompany the table. The [verification notes](wave2.md) describe the output checks and their limits.

## Warm input files

| Board | Operation | Before ms | After ms | Speedup | Reduction | Check |
|---|---|---:|---:|---:|---:|---|
| jetson | shove | 20971.58582 | 11062.909625 | 1.896× | 47.25% | preview counts |
| hubble | walkaround | 13802.334638 | 4880.556351 | 2.828× | 64.64% | preview counts |
| hubble | shove | 13484.679461 | 4106.964149 | 3.283× | 69.54% | preview counts |
| miner | shove | 13420.888104 | 6022.30294 | 2.229× | 55.13% | preview counts |
| miner | walkaround | 12388.573485 | 5188.653309 | 2.388× | 58.12% | preview counts |
| jetson | render | 9731.73761 | 4947.624177 | 1.967× | 49.16% | seeded scalar |
| jetson | walkaround | 8217.929976 | 4678.052016 | 1.757× | 43.08% | preview counts |
| hubble | render | 6002.578145 | 1141.636678 | 5.258× | 80.98% | seeded scalar |
| jetson | drc_cli | 5550.110477 | 8478.956923 | 0.655× | -52.77% | normalized |
| jetson | pdf | 3770.499926 | 3552.374501 | 1.061× | 5.79% | normalized |
| libraries | fp_search | 3612.62879 | 3574.825404 | 1.011× | 1.05% | byte exact |
| miner | render | 3494.509741 | 1380.319166 | 2.532× | 60.50% | seeded scalar |
| jetson | drc_engine | 3370.19947 | 1969.585055 | 1.711× | 41.56% | byte exact |
| hubble | drc_cli | 2950.347268 | 2753.747558 | 1.071× | 6.66% | normalized |
| miner | drc_cli | 2548.132912 | 2346.311374 | 1.086× | 7.92% | normalized |
| hubble | step | 2478.60994 | 2418.399673 | 1.025× | 2.43% | normalized |
| jetson | svg | 2196.602201 | 2114.97396 | 1.039× | 3.72% | version control |
| jetson | gerbers | 2166.760451 | 2006.670467 | 1.080× | 7.39% | version control |
| jetson | step | 1975.130175 | 1624.132101 | 1.216× | 17.77% | normalized |
| miner | step | 1868.396863 | 3665.003981 | 0.510× | -96.16% | normalized |
| jetson | erc | 1803.332094 | 1959.3163 | 0.920× | -8.65% | normalized |
| jetson | opengl | 1586.915401 | 1507.316206 | 1.053× | 5.02% | byte exact |
| hubble | erc | 1550.51354 | 1582.944661 | 0.980× | -2.09% | normalized |
| miner | erc | 1466.199609 | 1417.787065 | 1.034× | 3.30% | normalized |
| jetson | drill | 1441.938626 | 1337.028694 | 1.078× | 7.28% | version control |
| miner | svg | 1239.414362 | 1130.083196 | 1.097× | 8.82% | version control |
| jetson | pcb_load | 962.459311 | 890.788536 | 1.080× | 7.45% | byte exact |
| libraries | sym_search | 887.533157 | 864.394822 | 1.027× | 2.61% | byte exact |
| miner | pdf | 707.297355 | 578.231348 | 1.223× | 18.25% | normalized |
| jetson | sch_load | 574.566927 | 486.802076 | 1.180× | 15.27% | byte exact |
| jetson | fill | 371.88293 | 395.520094 | 0.940× | -6.36% | byte exact |
| hubble | pdf | 329.600767 | 275.405292 | 1.197× | 16.44% | normalized |
| miner | gerbers | 311.885887 | 297.298894 | 1.049× | 4.68% | version control |
| hubble | svg | 301.150089 | 233.744628 | 1.288× | 22.38% | version control |
| hubble | gerbers | 293.005753 | 223.983073 | 1.308× | 23.56% | version control |
| miner | opengl | 250.340234 | 239.29982 | 1.046× | 4.41% | byte exact |
| miner | drc_engine | 220.866651 | 218.610513 | 1.010× | 1.02% | byte exact |
| miner | drill | 219.979693 | 213.180843 | 1.032× | 3.09% | version control |
| hubble | drill | 180.582118 | 145.549674 | 1.241× | 19.40% | version control |
| jetson | connectivity | 157.905151 | 143.508317 | 1.100× | 9.12% | byte exact |
| hubble | opengl | 141.015611 | 137.579368 | 1.025× | 2.44% | byte exact |
| hubble | drc_engine | 117.487785 | 113.249568 | 1.037× | 3.61% | byte exact |
| miner | fill | 114.610182 | 115.166173 | 0.995× | -0.49% | byte exact |
| miner | sch_load | 60.08556 | 56.791319 | 1.058× | 5.48% | byte exact |
| hubble | sch_load | 56.545484 | 53.559425 | 1.056× | 5.28% | byte exact |
| miner | pcb_load | 37.587903 | 35.12282 | 1.070× | 6.56% | byte exact |
| hubble | fill | 30.922755 | 33.01853 | 0.937× | -6.78% | byte exact |
| miner | connectivity | 27.146803 | 24.107704 | 1.126× | 11.20% | byte exact |
| jetson | ratsnest | 16.641099 | 19.437248 | 0.856× | -16.80% | byte exact |
| hubble | pcb_load | 11.647964 | 11.081282 | 1.051× | 4.87% | byte exact |
| hubble | connectivity | 3.582146 | 3.180296 | 1.126× | 11.22% | byte exact |
| hubble | ratsnest | 1.423413 | 1.528882 | 0.931× | -7.41% | byte exact |
| miner | ratsnest | 1.412492 | 1.374681 | 1.028× | 2.68% | byte exact |
| libraries | sym_table | 0.691338 | 0.698612 | 0.990× | -1.05% | byte exact |
| libraries | fp_table | 0.568015 | 0.536685 | 1.058× | 5.52% | byte exact |

## Cold input files

| Board | Operation | Before ms | After ms | Speedup | Reduction | Check |
|---|---|---:|---:|---:|---:|---|
| jetson | shove | 21478.174103 | 11249.921244 | 1.909× | 47.62% | preview counts |
| hubble | walkaround | 13971.562889 | 5845.906734 | 2.390× | 58.16% | preview counts |
| hubble | shove | 13286.929691 | 4111.128203 | 3.232× | 69.06% | preview counts |
| miner | walkaround | 12823.933082 | 5218.620463 | 2.457× | 59.31% | preview counts |
| miner | shove | 11041.556798 | 7898.156681 | 1.398× | 28.47% | preview counts |
| jetson | render | 10264.95134 | 4943.199618 | 2.077× | 51.84% | seeded scalar |
| jetson | walkaround | 8647.357757 | 5425.97397 | 1.594× | 37.25% | preview counts |
| libraries | fp_search | 7543.421744 | 4207.769977 | 1.793× | 44.22% | byte exact |
| jetson | drc_cli | 5136.785142 | 5548.48908 | 0.926× | -8.01% | normalized |
| hubble | render | 4409.01518 | 1172.489147 | 3.760× | 73.41% | seeded scalar |
| jetson | pdf | 3967.970811 | 3549.944363 | 1.118× | 10.54% | normalized |
| jetson | drc_engine | 3618.527188 | 1999.934535 | 1.809× | 44.73% | byte exact |
| miner | render | 3454.799874 | 2709.151383 | 1.275× | 21.58% | seeded scalar |
| hubble | drc_cli | 2846.913739 | 2947.550405 | 0.966× | -3.53% | normalized |
| hubble | step | 2794.265077 | 2506.375683 | 1.115× | 10.30% | normalized |
| miner | drc_cli | 2475.937654 | 2450.740015 | 1.010× | 1.02% | normalized |
| jetson | gerbers | 2377.975405 | 2023.890652 | 1.175× | 14.89% | version control |
| jetson | svg | 2224.356933 | 2036.176081 | 1.092× | 8.46% | version control |
| jetson | step | 2222.812251 | 1651.367851 | 1.346× | 25.71% | normalized |
| miner | step | 1895.165219 | 3074.6449 | 0.616× | -62.24% | normalized |
| jetson | erc | 1772.470995 | 3447.413812 | 0.514× | -94.50% | normalized |
| jetson | drill | 1769.216379 | 1692.986309 | 1.045× | 4.31% | version control |
| hubble | erc | 1611.683011 | 1635.958389 | 0.985× | -1.51% | normalized |
| jetson | opengl | 1538.715363 | 1501.422087 | 1.025× | 2.42% | byte exact |
| miner | erc | 1469.040824 | 1425.494608 | 1.031× | 2.96% | normalized |
| miner | svg | 1300.327688 | 1134.935114 | 1.146× | 12.72% | version control |
| jetson | pcb_load | 1248.471725 | 906.030969 | 1.378× | 27.43% | byte exact |
| libraries | sym_search | 1020.745537 | 881.315839 | 1.158× | 13.66% | byte exact |
| miner | pdf | 717.51885 | 586.069074 | 1.224× | 18.32% | normalized |
| jetson | sch_load | 601.816984 | 507.296054 | 1.186× | 15.71% | byte exact |
| jetson | fill | 374.073174 | 390.931433 | 0.957× | -4.51% | byte exact |
| hubble | pdf | 324.896669 | 283.974762 | 1.144× | 12.60% | normalized |
| miner | gerbers | 314.357673 | 299.83445 | 1.048× | 4.62% | version control |
| hubble | svg | 287.128265 | 239.511367 | 1.199× | 16.58% | version control |
| hubble | gerbers | 285.94176 | 229.138706 | 1.248× | 19.87% | version control |
| miner | opengl | 255.639349 | 249.115238 | 1.026× | 2.55% | byte exact |
| miner | drill | 225.167807 | 218.7199 | 1.029× | 2.86% | version control |
| miner | drc_engine | 217.708276 | 224.330594 | 0.970× | -3.04% | byte exact |
| hubble | drill | 189.154623 | 149.127742 | 1.268× | 21.16% | version control |
| hubble | opengl | 172.033576 | 174.863262 | 0.984× | -1.64% | byte exact |
| jetson | connectivity | 163.271542 | 137.738573 | 1.185× | 15.64% | byte exact |
| hubble | drc_engine | 123.662124 | 113.204873 | 1.092× | 8.46% | byte exact |
| miner | fill | 116.575359 | 111.768547 | 1.043× | 4.12% | byte exact |
| miner | sch_load | 96.401076 | 64.826399 | 1.487× | 32.75% | byte exact |
| miner | pcb_load | 93.358942 | 39.523845 | 2.362× | 57.66% | byte exact |
| hubble | sch_load | 66.580206 | 170.561683 | 0.390× | -156.17% | byte exact |
| hubble | fill | 31.186343 | 32.398366 | 0.963× | -3.89% | byte exact |
| miner | connectivity | 24.08482 | 26.452298 | 0.911× | -9.83% | byte exact |
| hubble | pcb_load | 15.781072 | 37.278277 | 0.423× | -136.22% | byte exact |
| jetson | ratsnest | 15.513145 | 17.368375 | 0.893× | -11.96% | byte exact |
| libraries | sym_table | 5.11723 | 3.812802 | 1.342× | 25.49% | byte exact |
| libraries | fp_table | 4.508649 | 1.132812 | 3.980× | 74.87% | byte exact |
| hubble | connectivity | 3.385705 | 3.348384 | 1.011× | 1.10% | byte exact |
| hubble | ratsnest | 1.339714 | 1.336508 | 1.002× | 0.24% | byte exact |
| miner | ratsnest | 1.306632 | 1.373689 | 0.951× | -5.13% | byte exact |
