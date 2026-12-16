# Combined before and after timings

All times are median wall milliseconds. Each cell uses three fresh processes. Speedup divides the Phase 1 median by the combined median. Negative reductions indicate slower measurements. [CPU times, p95, move tails and assertions](wave2.csv) accompany the table. The [verification notes](wave2.md) describe the output checks and their limits.

## Warm input files

| Board | Operation | Before ms | After ms | Speedup | Reduction | Check |
|---|---|---:|---:|---:|---:|---|
| jetson | shove | 20971.58582 | 8553.730104 | 2.452× | 59.21% | preview counts |
| hubble | walkaround | 13802.334638 | 2968.062672 | 4.650× | 78.50% | preview counts |
| hubble | shove | 13484.679461 | 2789.896458 | 4.833× | 79.31% | preview counts |
| miner | shove | 13420.888104 | 4578.88116 | 2.931× | 65.88% | preview counts |
| miner | walkaround | 12388.573485 | 3560.719215 | 3.479× | 71.26% | preview counts |
| jetson | render | 9731.73761 | 4237.870512 | 2.296× | 56.45% | seeded scalar |
| jetson | walkaround | 8217.929976 | 2107.649102 | 3.899× | 74.35% | preview counts |
| hubble | render | 6002.578145 | 1054.252255 | 5.694× | 82.44% | seeded scalar |
| jetson | drc_cli | 5550.110477 | 5578.044574 | 0.995× | -0.50% | normalized |
| jetson | pdf | 3770.499926 | 3945.345018 | 0.956× | -4.64% | normalized |
| libraries | fp_search | 3612.62879 | 3589.528885 | 1.006× | 0.64% | byte exact |
| miner | render | 3494.509741 | 1131.727742 | 3.088× | 67.61% | seeded scalar |
| jetson | drc_engine | 3370.19947 | 2097.75253 | 1.607× | 37.76% | byte exact |
| hubble | drc_cli | 2950.347268 | 2755.893674 | 1.071× | 6.59% | normalized |
| miner | drc_cli | 2548.132912 | 2413.595772 | 1.056× | 5.28% | normalized |
| hubble | step | 2478.60994 | 2333.74793 | 1.062× | 5.84% | normalized |
| jetson | svg | 2196.602201 | 2112.721993 | 1.040× | 3.82% | version control |
| jetson | gerbers | 2166.760451 | 2273.599173 | 0.953× | -4.93% | version control |
| jetson | step | 1975.130175 | 1725.48393 | 1.145× | 12.64% | normalized |
| miner | step | 1868.396863 | 1905.601538 | 0.980× | -1.99% | normalized |
| jetson | erc | 1803.332094 | 1717.775776 | 1.050× | 4.74% | normalized |
| jetson | opengl | 1586.915401 | 1533.863663 | 1.035× | 3.34% | byte exact |
| hubble | erc | 1550.51354 | 1565.610979 | 0.990× | -0.97% | normalized |
| miner | erc | 1466.199609 | 1474.09248 | 0.995× | -0.54% | normalized |
| jetson | drill | 1441.938626 | 1452.784562 | 0.993× | -0.75% | version control |
| miner | svg | 1239.414362 | 1162.149262 | 1.066× | 6.23% | version control |
| jetson | pcb_load | 962.459311 | 955.203988 | 1.008× | 0.75% | byte exact |
| libraries | sym_search | 887.533157 | 875.465832 | 1.014× | 1.36% | byte exact |
| miner | pdf | 707.297355 | 603.020645 | 1.173× | 14.74% | normalized |
| jetson | sch_load | 574.566927 | 803.754364 | 0.715× | -39.89% | byte exact |
| jetson | fill | 371.88293 | 395.02155 | 0.941× | -6.22% | byte exact |
| hubble | pdf | 329.600767 | 300.979469 | 1.095× | 8.68% | normalized |
| miner | gerbers | 311.885887 | 318.701216 | 0.979× | -2.19% | version control |
| hubble | svg | 301.150089 | 239.53931 | 1.257× | 20.46% | version control |
| hubble | gerbers | 293.005753 | 236.502438 | 1.239× | 19.28% | version control |
| miner | opengl | 250.340234 | 251.056126 | 0.997× | -0.29% | byte exact |
| miner | drc_engine | 220.866651 | 225.65542 | 0.979× | -2.17% | byte exact |
| miner | drill | 219.979693 | 226.947783 | 0.969× | -3.17% | version control |
| hubble | drill | 180.582118 | 161.047231 | 1.121× | 10.82% | version control |
| jetson | connectivity | 157.905151 | 150.882062 | 1.047× | 4.45% | byte exact |
| hubble | opengl | 141.015611 | 142.247485 | 0.991× | -0.87% | byte exact |
| hubble | drc_engine | 117.487785 | 117.581258 | 0.999× | -0.08% | byte exact |
| miner | fill | 114.610182 | 118.795534 | 0.965× | -3.65% | byte exact |
| miner | sch_load | 60.08556 | 58.084764 | 1.034× | 3.33% | byte exact |
| hubble | sch_load | 56.545484 | 56.769908 | 0.996× | -0.40% | byte exact |
| miner | pcb_load | 37.587903 | 37.734847 | 0.996× | -0.39% | byte exact |
| hubble | fill | 30.922755 | 31.596802 | 0.979× | -2.18% | byte exact |
| miner | connectivity | 27.146803 | 25.142538 | 1.080× | 7.38% | byte exact |
| jetson | ratsnest | 16.641099 | 18.084513 | 0.920× | -8.67% | byte exact |
| hubble | pcb_load | 11.647964 | 12.152217 | 0.959× | -4.33% | byte exact |
| hubble | connectivity | 3.582146 | 3.526808 | 1.016× | 1.54% | byte exact |
| hubble | ratsnest | 1.423413 | 1.45432 | 0.979× | -2.17% | byte exact |
| miner | ratsnest | 1.412492 | 1.41221 | 1.000× | 0.02% | byte exact |
| libraries | sym_table | 0.691338 | 0.678052 | 1.020× | 1.92% | byte exact |
| libraries | fp_table | 0.568015 | 0.55025 | 1.032× | 3.13% | byte exact |

## Cold input files

| Board | Operation | Before ms | After ms | Speedup | Reduction | Check |
|---|---|---:|---:|---:|---:|---|
| jetson | shove | 21478.174103 | 8502.903598 | 2.526× | 60.41% | preview counts |
| hubble | walkaround | 13971.562889 | 2973.271445 | 4.699× | 78.72% | preview counts |
| hubble | shove | 13286.929691 | 2756.762952 | 4.820× | 79.25% | preview counts |
| miner | walkaround | 12823.933082 | 3529.141998 | 3.634× | 72.48% | preview counts |
| miner | shove | 11041.556798 | 4524.196246 | 2.441× | 59.03% | preview counts |
| jetson | render | 10264.95134 | 4344.073576 | 2.363× | 57.68% | seeded scalar |
| jetson | walkaround | 8647.357757 | 2137.826174 | 4.045× | 75.28% | preview counts |
| libraries | fp_search | 7543.421744 | 3710.180188 | 2.033× | 50.82% | byte exact |
| jetson | drc_cli | 5136.785142 | 5416.557983 | 0.948× | -5.45% | normalized |
| hubble | render | 4409.01518 | 1088.00899 | 4.052× | 75.32% | seeded scalar |
| jetson | pdf | 3967.970811 | 4275.947196 | 0.928× | -7.76% | normalized |
| jetson | drc_engine | 3618.527188 | 2111.877246 | 1.713× | 41.64% | byte exact |
| miner | render | 3454.799874 | 1125.283477 | 3.070× | 67.43% | seeded scalar |
| hubble | drc_cli | 2846.913739 | 2756.810628 | 1.033× | 3.16% | normalized |
| hubble | step | 2794.265077 | 2373.371708 | 1.177× | 15.06% | normalized |
| miner | drc_cli | 2475.937654 | 2479.482117 | 0.999× | -0.14% | normalized |
| jetson | gerbers | 2377.975405 | 2214.350809 | 1.074× | 6.88% | version control |
| jetson | svg | 2224.356933 | 2573.185728 | 0.864× | -15.68% | version control |
| jetson | step | 2222.812251 | 1716.088315 | 1.295× | 22.80% | normalized |
| miner | step | 1895.165219 | 1864.973351 | 1.016× | 1.59% | normalized |
| jetson | erc | 1772.470995 | 2103.336358 | 0.843× | -18.67% | normalized |
| jetson | drill | 1769.216379 | 1455.264401 | 1.216× | 17.75% | version control |
| hubble | erc | 1611.683011 | 1557.596746 | 1.035× | 3.36% | normalized |
| jetson | opengl | 1538.715363 | 1542.52521 | 0.998× | -0.25% | byte exact |
| miner | erc | 1469.040824 | 1467.524312 | 1.001× | 0.10% | normalized |
| miner | svg | 1300.327688 | 1185.665415 | 1.097× | 8.82% | version control |
| jetson | pcb_load | 1248.471725 | 1667.180393 | 0.749× | -33.54% | byte exact |
| libraries | sym_search | 1020.745537 | 887.378898 | 1.150× | 13.07% | byte exact |
| miner | pdf | 717.51885 | 597.1154 | 1.202× | 16.78% | normalized |
| jetson | sch_load | 601.816984 | 969.53747 | 0.621× | -61.10% | byte exact |
| jetson | fill | 374.073174 | 386.112084 | 0.969× | -3.22% | byte exact |
| hubble | pdf | 324.896669 | 302.361712 | 1.075× | 6.94% | normalized |
| miner | gerbers | 314.357673 | 326.196418 | 0.964× | -3.77% | version control |
| hubble | svg | 287.128265 | 232.834524 | 1.233× | 18.91% | version control |
| hubble | gerbers | 285.94176 | 235.605633 | 1.214× | 17.60% | version control |
| miner | opengl | 255.639349 | 258.562579 | 0.989× | -1.14% | byte exact |
| miner | drill | 225.167807 | 233.20849 | 0.966× | -3.57% | version control |
| miner | drc_engine | 217.708276 | 269.715176 | 0.807× | -23.89% | byte exact |
| hubble | drill | 189.154623 | 161.290932 | 1.173× | 14.73% | version control |
| hubble | opengl | 172.033576 | 176.4795 | 0.975× | -2.58% | byte exact |
| jetson | connectivity | 163.271542 | 155.637133 | 1.049× | 4.68% | byte exact |
| hubble | drc_engine | 123.662124 | 116.36581 | 1.063× | 5.90% | byte exact |
| miner | fill | 116.575359 | 115.825959 | 1.006× | 0.64% | byte exact |
| miner | sch_load | 96.401076 | 58.211053 | 1.656× | 39.62% | byte exact |
| miner | pcb_load | 93.358942 | 39.701456 | 2.352× | 57.47% | byte exact |
| hubble | sch_load | 66.580206 | 60.399341 | 1.102× | 9.28% | byte exact |
| hubble | fill | 31.186343 | 31.993692 | 0.975× | -2.59% | byte exact |
| miner | connectivity | 24.08482 | 24.886474 | 0.968× | -3.33% | byte exact |
| hubble | pcb_load | 15.781072 | 13.494053 | 1.169× | 14.49% | byte exact |
| jetson | ratsnest | 15.513145 | 17.285743 | 0.897× | -11.43% | byte exact |
| libraries | sym_table | 5.11723 | 2.420487 | 2.114× | 52.70% | byte exact |
| libraries | fp_table | 4.508649 | 1.525544 | 2.955× | 66.16% | byte exact |
| hubble | connectivity | 3.385705 | 3.587813 | 0.944× | -5.97% | byte exact |
| hubble | ratsnest | 1.339714 | 1.340204 | 1.000× | -0.04% | byte exact |
| miner | ratsnest | 1.306632 | 1.40136 | 0.932× | -7.25% | byte exact |
