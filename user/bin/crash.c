int main(void) {
    /* Force a real load at address zero even under optimization. */
    __asm__ volatile("movl 0, %%eax" ::: "eax", "memory");
    return 0;
}
