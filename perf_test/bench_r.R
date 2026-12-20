# bench_r.R - R benchmark, same workloads as bench_atv1.at
# Run: Rscript bench_r.R
# NOTE: fib uses 30 (R recursion overhead ~3us/call, fib(32) would take >30s)

fib <- function(n) {
    if (n <= 1) n else fib(n - 1) + fib(n - 2)
}

empty <- function() 0L

ms0 <- function() as.numeric(Sys.time()) * 1000

emit <- function(name, t1, t2) {
    cat(sprintf("PERF %s=%.1f\n", name, t2 - t1))
}

# [1] fib(30)
t1 <- ms0(); f <- fib(30); t2 <- ms0(); emit("fib30", t1, t2)

# [2] int loop 1e7 (numeric accumulator: R int overflows at 2^31)
t1 <- ms0(); s <- 0
for (i in 0:9999999) s <- s + i
t2 <- ms0(); emit("sum1e7", t1, t2)

# [3] mul+mod 1e6
t1 <- ms0(); r3 <- 0
for (i in 0:999999) r3 <- (r3 * 7 + 13) %% 1000003
t2 <- ms0(); emit("mulmod1e6", t1, t2)

# [4] double add 1e6
t1 <- ms0(); f4 <- 0.0
for (i in 0:999999) f4 <- f4 + 1.5
t2 <- ms0(); emit("dbladd1e6", t1, t2)

# [5] branch 1e7
t1 <- ms0(); a5 <- 0; b5 <- 0
for (i in 0:9999999) {
    if (i %% 2 == 0) a5 <- a5 + i else b5 <- b5 + i
}
t2 <- ms0(); emit("branch1e7", t1, t2)

# [6] empty call 1e6
t1 <- ms0(); x6 <- 0
for (i in 0:999999) x6 <- x6 + empty()
t2 <- ms0(); emit("call1e6", t1, t2)

# [7] str concat 3e4 (paste0)
t1 <- ms0(); st <- ""
for (i in 0:29999) st <- paste0(st, "a")
t2 <- ms0(); emit("concat3e4", t1, t2)

# [8] list add 1e5 + walk (preallocated vector, idiomatic R)
t1 <- ms0(); l <- numeric(100000)
for (i in 0:99999) l[i + 1] <- i
s8 <- sum(l)
t2 <- ms0(); emit("list1e5", t1, t2)

# [9] dict insert+find 1e4 (hash environment)
t1 <- ms0(); d <- new.env(hash = TRUE, parent = emptyenv())
for (i in 0:9999) d[[paste0("key", i)]] <- i
hits <- 0L
for (i in 0:9999) {
    if (exists(paste0("key", i), envir = d, inherits = FALSE)) hits <- hits + 1L
}
t2 <- ms0(); emit("dict1e4", t1, t2)

# [10] nested loop 500x500
t1 <- ms0(); s10 <- 0
for (i in 0:499) {
    for (j in 0:499) s10 <- s10 + i * j
}
t2 <- ms0(); emit("nest250k", t1, t2)

cat(sprintf("checksum: %.0f %.0f %.0f %.0f %.0f %.0f %.0f %.0f\n", f, s, r3, a5 + b5, x6, s8, s10, hits))
cat(sprintf("dblcheck: %.1f slen=%d\n", f4, nchar(st)))
