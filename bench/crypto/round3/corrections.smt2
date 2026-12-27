; Bit-vector models of the two correction tails in residue.h and the
; short sum in specialize.h. Each query asks for a counterexample.
; These model formulas, not C source, the compiler or machine code.
(set-logic QF_BV)
(define-sort W () (_ BitVec 64))
(define-sort D () (_ BitVec 256))
(define-fun high () W #x0800000000000011)
(define-fun zero () W #x0000000000000000)
(define-fun one () W #x0000000000000001)
(define-fun pack ((h W) (z W) (y W) (x W)) D
  (concat (concat h z) (concat y x)))
(define-fun p () D (pack high zero zero one))
(declare-const x W)
(declare-const y W)
(declare-const z W)
(declare-const h W)
(declare-const k W)
(define-fun t () D (pack h z y x))
; The low 256 bits of k*p are [k*high, 0, 0, k] for every 64-bit k.
(define-fun correction () D (pack (bvmul k high) zero zero k))
(define-fun flag ((b Bool)) W (ite b one zero))

; fe_sub after the four-limb difference. The low correction wraps
; exactly when the new low word compares below k. Short-circuit
; increments continue only while their results are zero.
(define-fun x1 () W (bvadd x k))
(define-fun c0 () Bool (bvult x1 k))
(define-fun y1 () W (bvadd y (flag c0)))
(define-fun c1 () Bool (and c0 (= y1 zero)))
(define-fun z1 () W (bvadd z (flag c1)))
(define-fun c2 () Bool (and c1 (= z1 zero)))
(define-fun h1 () W (bvadd (bvadd h (flag c2)) (bvmul k high)))
(push)
(assert (distinct (pack h1 z1 y1 x1)
                  (bvadd t correction)))
(check-sat)
(pop)

; fe_tidy takes k = max(0, floor(t/2^251)-1). Post-decrements
; test the original values. Check the output range as well.
(define-fun q () W (bvlshr h (_ bv59 64)))
(define-fun b0 () Bool (bvult x k))
(define-fun b1 () Bool (and b0 (= y zero)))
(define-fun b2 () Bool (and b1 (= z zero)))
(define-fun tidy () D
  (pack (bvsub (bvsub h (flag b2)) (bvmul k high))
        (bvsub z (flag b1)) (bvsub y (flag b0)) (bvsub x k)))
(push)
(assert (= k (bvsub q (flag (distinct q zero)))))
(assert (or (distinct tidy (bvsub t correction))
            (bvuge tidy (bvadd p p))))
(check-sat)
(pop)

; cvm_felt_result with both high words zero. Track exactly the
; unsigned 128-bit sums and carries used in the C expression.
(define-sort U () (_ BitVec 128))
(define-fun wide ((v W)) U ((_ zero_extend 64) v))
(define-fun lo ((v U)) W ((_ extract 63 0) v))
(define-fun hi ((v U)) W ((_ extract 127 64) v))
(declare-const u W)
(declare-const v W)
(declare-const w W)
(define-fun a () U (bvadd (wide x) (wide u)))
(define-fun b () U (bvadd (bvadd (wide y) (wide v)) (wide (hi a))))
(define-fun c () U (bvadd (bvadd (wide z) (wide w)) (wide (hi b))))
(define-fun s () D (pack (hi c) (lo c) (lo b) (lo a)))
(assert (or (distinct s (bvadd (pack zero z y x) (pack zero w v u))) (bvuge s p)))
(check-sat)
