# R 基准 — 与 AT/C/Go/Python 同算法同 N
fib <- function(n) {
  if (n < 2) return(n)
  return(fib(n-1) + fib(n-2))
}

us <- function() as.numeric(Sys.time()) * 1e6

N1 <- 20000000
N2 <- 20000000
N3 <- 100000
N4 <- 2000000

t0 <- us()
s1 <- 0
i <- 0
while (i < N1) { s1 <- s1 + i; i <- i + 1 }
cat(sprintf("int_loop|%d|%s\n", as.integer(us() - t0), format(s1, scientific=FALSE)))

t0 <- us()
f <- 1.5
j <- 0
while (j < N2) { f <- f + 0.25; j <- j + 1 }
cat(sprintf("float_loop|%d|%.1f\n", as.integer(us() - t0), f))

t0 <- us()
fb <- fib(28)
cat(sprintf("fib28|%d|%d\n", as.integer(us() - t0), fb))

t0 <- us()
s <- ""
k <- 0
while (k < N3) { s <- paste0(s, "x"); k <- k + 1 }
cat(sprintf("string_concat|%d|%d\n", as.integer(us() - t0), nchar(s)))

t0 <- us()
arr <- numeric(N4)
m <- 0
while (m < N4) { arr[m + 1] <- m; m <- m + 1 }
s5 <- 0
p <- 1
while (p <= N4) { s5 <- s5 + arr[p]; p <- p + 1 }
cat(sprintf("list_ops|%d|%s\n", as.integer(us() - t0), format(s5, scientific=FALSE)))

cat("DONE\n")
