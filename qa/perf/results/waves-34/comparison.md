# Combined before and after timings

All times are median wall milliseconds. Each cell uses three fresh processes. Speedup divides the Phase 1 median by the combined median. Negative reductions indicate slower measurements. [CPU times, p95, move tails and assertions](wave4.csv) accompany the table. The [verification notes](wave4.md) describe the output checks and their limits.

## Warm input files

| Board | Operation | Before ms | After ms | Speedup | Reduction | Check |
|---|---|---:|---:|---:|---:|---|
| jetson | shove | 20971.58582 | 8639.095455 | 2.428× | 58.81% | preview counts |
| hubble | walkaround | 13802.334638 | 2920.200917 | 4.727× | 78.84% | preview counts |
| hubble | shove | 13484.679461 | 2605.802161 | 5.175× | 80.68% | preview counts |
| miner | shove | 13420.888104 | 4464.057638 | 3.006× | 66.74% | preview counts |
| miner | walkaround | 12388.573485 | 3812.201831 | 3.250× | 69.23% | preview counts |
| jetson | render | 9731.73761 | 4001.044142 | 2.432× | 58.89% | seeded scalar |
| jetson | walkaround | 8217.929976 | 2238.636765 | 3.671× | 72.76% | preview counts |
| hubble | render | 6002.578145 | 1173.384257 | 5.116× | 80.45% | seeded scalar |
| jetson | drc_cli | 5550.110477 | 4806.915054 | 1.155× | 13.39% | normalized |
| jetson | pdf | 3770.499926 | 2529.884048 | 1.490× | 32.90% | normalized |
| libraries | fp_search | 3612.62879 | 629.121818 | 5.742× | 82.59% | byte exact |
| miner | render | 3494.509741 | 1157.012813 | 3.020× | 66.89% | seeded scalar |
| jetson | drc_engine | 3370.19947 | 1767.697018 | 1.907× | 47.55% | byte exact |
| hubble | drc_cli | 2950.347268 | 711.442876 | 4.147× | 75.89% | normalized |
| miner | drc_cli | 2548.132912 | 931.793334 | 2.735× | 63.43% | normalized |
| hubble | step | 2478.60994 | 2427.493192 | 1.021× | 2.06% | normalized |
| jetson | svg | 2196.602201 | 1868.793256 | 1.175× | 14.92% | version control |
| jetson | gerbers | 2166.760451 | 2012.692841 | 1.077× | 7.11% | version control |
| jetson | step | 1975.130175 | 1679.947403 | 1.176× | 14.94% | normalized |
| miner | step | 1868.396863 | 2082.426441 | 0.897× | -11.46% | normalized |
| jetson | erc | 1803.332094 | 1090.210046 | 1.654× | 39.54% | normalized |
| jetson | opengl | 1586.915401 | 1565.898547 | 1.013× | 1.32% | byte exact |
| hubble | erc | 1550.51354 | 1334.463193 | 1.162× | 13.93% | normalized |
| miner | erc | 1466.199609 | 788.026862 | 1.861× | 46.25% | normalized |
| jetson | drill | 1441.938626 | 1267.528005 | 1.138× | 12.10% | version control |
| miner | svg | 1239.414362 | 1150.168868 | 1.078× | 7.20% | version control |
| jetson | pcb_load | 962.459311 | 836.522464 | 1.151× | 13.08% | byte exact |
| libraries | sym_search | 887.533157 | 352.744413 | 2.516× | 60.26% | byte exact |
| miner | pdf | 707.297355 | 362.644346 | 1.950× | 48.73% | normalized |
| jetson | sch_load | 574.566927 | 509.354546 | 1.128× | 11.35% | byte exact |
| jetson | fill | 371.88293 | 364.362195 | 1.021× | 2.02% | byte exact |
| hubble | pdf | 329.600767 | 245.625232 | 1.342× | 25.48% | normalized |
| miner | gerbers | 311.885887 | 288.263416 | 1.082× | 7.57% | version control |
| hubble | svg | 301.150089 | 225.412624 | 1.336× | 25.15% | version control |
| hubble | gerbers | 293.005753 | 234.94865 | 1.247× | 19.81% | version control |
| miner | opengl | 250.340234 | 238.408183 | 1.050× | 4.77% | byte exact |
| miner | drc_engine | 220.866651 | 212.59445 | 1.039× | 3.75% | byte exact |
| miner | drill | 219.979693 | 201.443179 | 1.092× | 8.43% | version control |
| hubble | drill | 180.582118 | 146.946868 | 1.229× | 18.63% | version control |
| jetson | connectivity | 157.905151 | 119.055155 | 1.326× | 24.60% | byte exact |
| hubble | opengl | 141.015611 | 132.093495 | 1.068× | 6.33% | byte exact |
| hubble | drc_engine | 117.487785 | 114.544454 | 1.026× | 2.51% | byte exact |
| miner | fill | 114.610182 | 109.896051 | 1.043× | 4.11% | byte exact |
| miner | sch_load | 60.08556 | 54.184782 | 1.109× | 9.82% | byte exact |
| hubble | sch_load | 56.545484 | 52.550882 | 1.076× | 7.06% | byte exact |
| miner | pcb_load | 37.587903 | 33.274744 | 1.130× | 11.47% | byte exact |
| hubble | fill | 30.922755 | 32.846364 | 0.941× | -6.22% | byte exact |
| miner | connectivity | 27.146803 | 22.849075 | 1.188× | 15.83% | byte exact |
| jetson | ratsnest | 16.641099 | 14.635761 | 1.137× | 12.05% | byte exact |
| hubble | pcb_load | 11.647964 | 10.499187 | 1.109× | 9.86% | byte exact |
| hubble | connectivity | 3.582146 | 2.972712 | 1.205× | 17.01% | byte exact |
| hubble | ratsnest | 1.423413 | 1.377556 | 1.033× | 3.22% | byte exact |
| miner | ratsnest | 1.412492 | 1.419094 | 0.995× | -0.47% | byte exact |
| libraries | sym_table | 0.691338 | 0.754156 | 0.917× | -9.09% | byte exact |
| libraries | fp_table | 0.568015 | 0.60292 | 0.942× | -6.15% | byte exact |

## Cold input files

| Board | Operation | Before ms | After ms | Speedup | Reduction | Check |
|---|---|---:|---:|---:|---:|---|
| jetson | shove | 21478.174103 | 8464.360218 | 2.537× | 60.59% | preview counts |
| hubble | walkaround | 13971.562889 | 2953.787492 | 4.730× | 78.86% | preview counts |
| hubble | shove | 13286.929691 | 2617.192974 | 5.077× | 80.30% | preview counts |
| miner | walkaround | 12823.933082 | 3606.772379 | 3.556× | 71.87% | preview counts |
| miner | shove | 11041.556798 | 4497.484683 | 2.455× | 59.27% | preview counts |
| jetson | render | 10264.95134 | 4069.045376 | 2.523× | 60.36% | seeded scalar |
| jetson | walkaround | 8647.357757 | 2193.200927 | 3.943× | 74.64% | preview counts |
| libraries | fp_search | 7543.421744 | 1123.467247 | 6.714× | 85.11% | byte exact |
| jetson | drc_cli | 5136.785142 | 4819.429403 | 1.066× | 6.18% | normalized |
| hubble | render | 4409.01518 | 1484.884071 | 2.969× | 66.32% | seeded scalar |
| jetson | pdf | 3967.970811 | 2290.247452 | 1.733× | 42.28% | normalized |
| jetson | drc_engine | 3618.527188 | 1788.750819 | 2.023× | 50.57% | byte exact |
| miner | render | 3454.799874 | 1182.890586 | 2.921× | 65.76% | seeded scalar |
| hubble | drc_cli | 2846.913739 | 840.283898 | 3.388× | 70.48% | normalized |
| hubble | step | 2794.265077 | 2647.484411 | 1.055× | 5.25% | normalized |
| miner | drc_cli | 2475.937654 | 912.593631 | 2.713× | 63.14% | normalized |
| jetson | gerbers | 2377.975405 | 2191.876659 | 1.085× | 7.83% | version control |
| jetson | svg | 2224.356933 | 2171.601512 | 1.024× | 2.37% | version control |
| jetson | step | 2222.812251 | 1710.929962 | 1.299× | 23.03% | normalized |
| miner | step | 1895.165219 | 2174.854584 | 0.871× | -14.76% | normalized |
| jetson | erc | 1772.470995 | 1148.95347 | 1.543× | 35.18% | normalized |
| jetson | drill | 1769.216379 | 1285.259842 | 1.377× | 27.35% | version control |
| hubble | erc | 1611.683011 | 1463.704644 | 1.101× | 9.18% | normalized |
| jetson | opengl | 1538.715363 | 1568.249855 | 0.981× | -1.92% | byte exact |
| miner | erc | 1469.040824 | 778.985591 | 1.886× | 46.97% | normalized |
| miner | svg | 1300.327688 | 1157.733686 | 1.123× | 10.97% | version control |
| jetson | pcb_load | 1248.471725 | 842.863938 | 1.481× | 32.49% | byte exact |
| libraries | sym_search | 1020.745537 | 402.765629 | 2.534× | 60.54% | byte exact |
| miner | pdf | 717.51885 | 364.813058 | 1.967× | 49.16% | normalized |
| jetson | sch_load | 601.816984 | 539.936508 | 1.115× | 10.28% | byte exact |
| jetson | fill | 374.073174 | 344.423514 | 1.086× | 7.93% | byte exact |
| hubble | pdf | 324.896669 | 289.077446 | 1.124× | 11.02% | normalized |
| miner | gerbers | 314.357673 | 293.596342 | 1.071× | 6.60% | version control |
| hubble | svg | 287.128265 | 248.653059 | 1.155× | 13.40% | version control |
| hubble | gerbers | 285.94176 | 275.541354 | 1.038× | 3.64% | version control |
| miner | opengl | 255.639349 | 241.53655 | 1.058× | 5.52% | byte exact |
| miner | drill | 225.167807 | 202.4695 | 1.112× | 10.08% | version control |
| miner | drc_engine | 217.708276 | 207.579325 | 1.049× | 4.65% | byte exact |
| hubble | drill | 189.154623 | 179.231218 | 1.055× | 5.25% | version control |
| hubble | opengl | 172.033576 | 402.197455 | 0.428× | -133.79% | byte exact |
| jetson | connectivity | 163.271542 | 119.883812 | 1.362× | 26.57% | byte exact |
| hubble | drc_engine | 123.662124 | 117.262604 | 1.055× | 5.18% | byte exact |
| miner | fill | 116.575359 | 115.396484 | 1.010× | 1.01% | byte exact |
| miner | sch_load | 96.401076 | 79.264647 | 1.216× | 17.78% | byte exact |
| miner | pcb_load | 93.358942 | 96.794371 | 0.965× | -3.68% | byte exact |
| hubble | sch_load | 66.580206 | 147.310155 | 0.452× | -121.25% | byte exact |
| hubble | fill | 31.186343 | 33.058556 | 0.943× | -6.00% | byte exact |
| miner | connectivity | 24.08482 | 21.560058 | 1.117× | 10.48% | byte exact |
| hubble | pcb_load | 15.781072 | 38.519804 | 0.410× | -144.09% | byte exact |
| jetson | ratsnest | 15.513145 | 19.209282 | 0.808× | -23.83% | byte exact |
| libraries | sym_table | 5.11723 | 2.106594 | 2.429× | 58.83% | byte exact |
| libraries | fp_table | 4.508649 | 2.669088 | 1.689× | 40.80% | byte exact |
| hubble | connectivity | 3.385705 | 2.953667 | 1.146× | 12.76% | byte exact |
| hubble | ratsnest | 1.339714 | 1.283759 | 1.044× | 4.18% | byte exact |
| miner | ratsnest | 1.306632 | 1.349623 | 0.968× | -3.29% | byte exact |
