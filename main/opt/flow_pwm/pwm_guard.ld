/* Constrain normal-vector jumps to IDF 6.1's unambiguous JAL decode range. */
ASSERT(__wrap__interrupt_handler >= _vector_table + 128 &&
       __wrap__interrupt_handler < _vector_table + 1024,
       "C3 PWM dispatch must be within the first 1024 bytes of the IDF vector table base")
