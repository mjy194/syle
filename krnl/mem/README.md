# Kernel physical memory

This directory owns the PMM implementation and its initialization contract.
Page-table construction/mapping is in `../paging/`; VM/HV page roles and
quarantine policy are owned above the kernel PMM.
