# Combined before and after timings

All times are median wall milliseconds. Each cell uses three fresh processes. Speedup divides the Phase 1 median by the combined median. Negative reductions indicate slower measurements. [CPU times, p95, move tails and assertions](wave5.csv) accompany the table. The [verification notes](wave5.md) describe the output checks and their limits.

## Warm input files

| Board | Operation | Before ms | After ms | Speedup | Reduction | Check |
|---|---|---:|---:|---:|---:|---|
| jetson | shove | 20971.58582 | 7544.449542 | 2.780× | 64.03% | preview counts |
| hubble | walkaround | 13802.334638 | 2328.203819 | 5.928× | 83.13% | preview counts |
| hubble | shove | 13484.679461 | 2132.884419 | 6.322× | 84.18% | preview counts |
| miner | shove | 13420.888104 | 3887.079065 | 3.453× | 71.04% | preview counts |
| miner | walkaround | 12388.573485 | 2282.581949 | 5.427× | 81.58% | preview counts |
| jetson | render | 9731.73761 | 3510.488719 | 2.772× | 63.93% | seeded scalar |
| jetson | walkaround | 8217.929976 | 1884.350934 | 4.361× | 77.07% | preview counts |
| hubble | render | 6002.578145 | 920.571436 | 6.520× | 84.66% | seeded scalar |
| jetson | drc_cli | 5550.110477 | 3888.171502 | 1.427× | 29.94% | normalized |
| jetson | pdf | 3770.499926 | 1997.690547 | 1.887× | 47.02% | normalized |
| libraries | fp_search | 3612.62879 | 85.750047 | 42.130× | 97.63% | byte exact |
| miner | render | 3494.509741 | 969.783119 | 3.603× | 72.25% | seeded scalar |
| jetson | drc_engine | 3370.19947 | 1345.522486 | 2.505× | 60.08% | byte exact |
| hubble | drc_cli | 2950.347268 | 448.467307 | 6.579× | 84.80% | normalized |
| miner | drc_cli | 2548.132912 | 707.835904 | 3.600× | 72.22% | normalized |
| hubble | step | 2478.60994 | 2271.141971 | 1.091× | 8.37% | normalized |
| jetson | svg | 2196.602201 | 1709.233375 | 1.285× | 22.19% | version control |
| jetson | gerbers | 2166.760451 | 1692.942244 | 1.280× | 21.87% | version control |
| jetson | step | 1975.130175 | 1534.425304 | 1.287× | 22.31% | normalized |
| miner | step | 1868.396863 | 1799.440342 | 1.038× | 3.69% | normalized |
| jetson | erc | 1803.332094 | 1069.500692 | 1.686× | 40.69% | normalized |
| jetson | opengl | 1586.915401 | 1429.694059 | 1.110× | 9.91% | byte exact |
| hubble | erc | 1550.51354 | 581.086035 | 2.668× | 62.52% | normalized |
| miner | erc | 1466.199609 | 631.18221 | 2.323× | 56.95% | normalized |
| jetson | drill | 1441.938626 | 1229.219065 | 1.173× | 14.75% | version control |
| miner | svg | 1239.414362 | 1132.385135 | 1.095× | 8.64% | version control |
| jetson | pcb_load | 962.459311 | 780.195076 | 1.234× | 18.94% | byte exact |
| libraries | sym_search | 887.533157 | 40.64415 | 21.837× | 95.42% | byte exact |
| miner | pdf | 707.297355 | 359.96864 | 1.965× | 49.11% | normalized |
| jetson | sch_load | 574.566927 | 453.784092 | 1.266× | 21.02% | byte exact |
| jetson | fill | 371.88293 | 322.482695 | 1.153× | 13.28% | byte exact |
| hubble | pdf | 329.600767 | 221.656334 | 1.487× | 32.75% | normalized |
| miner | gerbers | 311.885887 | 295.828163 | 1.054× | 5.15% | version control |
| hubble | svg | 301.150089 | 205.244905 | 1.467× | 31.85% | version control |
| hubble | gerbers | 293.005753 | 206.413345 | 1.420× | 29.55% | version control |
| miner | opengl | 250.340234 | 226.110017 | 1.107× | 9.68% | byte exact |
| miner | drc_engine | 220.866651 | 181.383557 | 1.218× | 17.88% | byte exact |
| miner | drill | 219.979693 | 210.400255 | 1.046× | 4.35% | version control |
| hubble | drill | 180.582118 | 132.680115 | 1.361× | 26.53% | version control |
| jetson | connectivity | 157.905151 | 111.077498 | 1.422× | 29.66% | byte exact |
| hubble | opengl | 141.015611 | 123.666978 | 1.140× | 12.30% | byte exact |
| hubble | drc_engine | 117.487785 | 107.323118 | 1.095× | 8.65% | byte exact |
| miner | fill | 114.610182 | 107.194174 | 1.069× | 6.47% | byte exact |
| miner | sch_load | 60.08556 | 53.28143 | 1.128× | 11.32% | byte exact |
| hubble | sch_load | 56.545484 | 47.76151 | 1.184× | 15.53% | byte exact |
| miner | pcb_load | 37.587903 | 39.691157 | 0.947× | -5.60% | byte exact |
| hubble | fill | 30.922755 | 31.331957 | 0.987× | -1.32% | byte exact |
| miner | connectivity | 27.146803 | 20.227506 | 1.342× | 25.49% | byte exact |
| jetson | ratsnest | 16.641099 | 13.987174 | 1.190× | 15.95% | byte exact |
| hubble | pcb_load | 11.647964 | 9.657074 | 1.206× | 17.09% | byte exact |
| hubble | connectivity | 3.582146 | 2.830803 | 1.265× | 20.97% | byte exact |
| hubble | ratsnest | 1.423413 | 1.250736 | 1.138× | 12.13% | byte exact |
| miner | ratsnest | 1.412492 | 1.335014 | 1.058× | 5.49% | byte exact |
| libraries | sym_table | 0.691338 | 0.661471 | 1.045× | 4.32% | byte exact |
| libraries | fp_table | 0.568015 | 0.514293 | 1.104× | 9.46% | byte exact |

## Cold input files

| Board | Operation | Before ms | After ms | Speedup | Reduction | Check |
|---|---|---:|---:|---:|---:|---|
| jetson | shove | 21478.174103 | 7699.778072 | 2.789× | 64.15% | preview counts |
| hubble | walkaround | 13971.562889 | 2332.056086 | 5.991× | 83.31% | preview counts |
| hubble | shove | 13286.929691 | 2146.341079 | 6.191× | 83.85% | preview counts |
| miner | walkaround | 12823.933082 | 2275.303993 | 5.636× | 82.26% | preview counts |
| miner | shove | 11041.556798 | 3888.391708 | 2.840× | 64.78% | preview counts |
| jetson | render | 10264.95134 | 3511.897814 | 2.923× | 65.79% | seeded scalar |
| jetson | walkaround | 8647.357757 | 1850.494002 | 4.673× | 78.60% | preview counts |
| libraries | fp_search | 7543.421744 | 634.606056 | 11.887× | 91.59% | byte exact |
| jetson | drc_cli | 5136.785142 | 3940.18308 | 1.304× | 23.29% | normalized |
| hubble | render | 4409.01518 | 996.735854 | 4.423× | 77.39% | seeded scalar |
| jetson | pdf | 3967.970811 | 2059.834068 | 1.926× | 48.09% | normalized |
| jetson | drc_engine | 3618.527188 | 1352.421986 | 2.676× | 62.63% | byte exact |
| miner | render | 3454.799874 | 996.032544 | 3.469× | 71.17% | seeded scalar |
| hubble | drc_cli | 2846.913739 | 461.807997 | 6.165× | 83.78% | normalized |
| hubble | step | 2794.265077 | 2270.218183 | 1.231× | 18.75% | normalized |
| miner | drc_cli | 2475.937654 | 702.990129 | 3.522× | 71.61% | normalized |
| jetson | gerbers | 2377.975405 | 1763.256778 | 1.349× | 25.85% | version control |
| jetson | svg | 2224.356933 | 1790.012651 | 1.243× | 19.53% | version control |
| jetson | step | 2222.812251 | 1675.690726 | 1.327× | 24.61% | normalized |
| miner | step | 1895.165219 | 1828.925797 | 1.036× | 3.50% | normalized |
| jetson | erc | 1772.470995 | 1075.954869 | 1.647× | 39.30% | normalized |
| jetson | drill | 1769.216379 | 1197.253839 | 1.478× | 32.33% | version control |
| hubble | erc | 1611.683011 | 595.874103 | 2.705× | 63.03% | normalized |
| jetson | opengl | 1538.715363 | 1394.610776 | 1.103× | 9.37% | byte exact |
| miner | erc | 1469.040824 | 602.385187 | 2.439× | 58.99% | normalized |
| miner | svg | 1300.327688 | 1138.258222 | 1.142× | 12.46% | version control |
| jetson | pcb_load | 1248.471725 | 767.180441 | 1.627× | 38.55% | byte exact |
| libraries | sym_search | 1020.745537 | 187.186702 | 5.453× | 81.66% | byte exact |
| miner | pdf | 717.51885 | 389.97403 | 1.840× | 45.65% | normalized |
| jetson | sch_load | 601.816984 | 477.180591 | 1.261× | 20.71% | byte exact |
| jetson | fill | 374.073174 | 312.28117 | 1.198× | 16.52% | byte exact |
| hubble | pdf | 324.896669 | 223.285635 | 1.455× | 31.27% | normalized |
| miner | gerbers | 314.357673 | 299.075124 | 1.051× | 4.86% | version control |
| hubble | svg | 287.128265 | 208.834063 | 1.375× | 27.27% | version control |
| hubble | gerbers | 285.94176 | 208.260278 | 1.373× | 27.17% | version control |
| miner | opengl | 255.639349 | 223.896931 | 1.142× | 12.42% | byte exact |
| miner | drill | 225.167807 | 214.737779 | 1.049× | 4.63% | version control |
| miner | drc_engine | 217.708276 | 182.277467 | 1.194× | 16.27% | byte exact |
| hubble | drill | 189.154623 | 135.150477 | 1.400× | 28.55% | version control |
| hubble | opengl | 172.033576 | 152.317735 | 1.129× | 11.46% | byte exact |
| jetson | connectivity | 163.271542 | 108.014085 | 1.512× | 33.84% | byte exact |
| hubble | drc_engine | 123.662124 | 107.232656 | 1.153× | 13.29% | byte exact |
| miner | fill | 116.575359 | 108.10119 | 1.078× | 7.27% | byte exact |
| miner | sch_load | 96.401076 | 54.359238 | 1.773× | 43.61% | byte exact |
| miner | pcb_load | 93.358942 | 34.310902 | 2.721× | 63.25% | byte exact |
| hubble | sch_load | 66.580206 | 53.224703 | 1.251× | 20.06% | byte exact |
| hubble | fill | 31.186343 | 31.233381 | 0.998× | -0.15% | byte exact |
| miner | connectivity | 24.08482 | 21.700071 | 1.110× | 9.90% | byte exact |
| hubble | pcb_load | 15.781072 | 10.912178 | 1.446× | 30.85% | byte exact |
| jetson | ratsnest | 15.513145 | 14.549628 | 1.066× | 6.21% | byte exact |
| libraries | sym_table | 5.11723 | 0.932714 | 5.486× | 81.77% | byte exact |
| libraries | fp_table | 4.508649 | 1.055566 | 4.271× | 76.59% | byte exact |
| hubble | connectivity | 3.385705 | 2.741796 | 1.235× | 19.02% | byte exact |
| hubble | ratsnest | 1.339714 | 1.182547 | 1.133× | 11.73% | byte exact |
| miner | ratsnest | 1.306632 | 1.359021 | 0.961× | -4.01% | byte exact |
