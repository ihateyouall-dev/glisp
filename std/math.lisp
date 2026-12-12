;;; math.lisp - Numerical and mathematical utilities

(defconst PI  3.141592653589793)
(defconst E   2.718281828459045)
(defconst PHI 1.618033988749895)

(defun 1+ (x)
  "Returns X plus one."
  (assert (number? x) "X must be number")
  (+ x 1))

(defun 1- (x)
  "Returns X minus one."
  (assert (number? x) "X must be number")
  (- x 1))

(defun even? (x)
  (assert (int? x) "X must be integer")
  (= (% x 2) 0))

(defun odd? (x)
  (assert (int? x) "X must be integer")
  (not (even? x)))

(defun abs (x)
  "Returns the absolute value of X."
  (if (float? x)
      ;; -0.0 is not less than zero, so its sign has to be dropped explicitly.
      (copysign x 1.0)
      (if (< x 0)
          (- 0 x)
          x)))

(defun min (first &rest rest)
  "Returns the smallest of FIRST and the values in REST."
  (let ((result first))
    (while rest
      (if (< (car rest) result)
          (set result (car rest)))
      (set rest (cdr rest)))
    result))

(defun max (first &rest rest)
  "Returns the largest of FIRST and the values in REST."
  (let ((result first))
    (while rest
      (if (> (car rest) result)
          (set result (car rest)))
      (set rest (cdr rest)))
    result))

(defun clamp (x low high)
  "Return LOW if X < LOW, HIGH if X > HIGH, X if LOW <= X <= HIGH."
  (cond
    ((< x low)  low)
    ((> x high) high)
    (else       x)))

(defun factorial (x)
  "Returns X factorial for a non-negative integer X."
  (assert (and (int? x) (>= x 0)) "X must be non-negative integer")
  (if (= x 0)
      1
      (* x (factorial (1- x)))))

(defun cbrt (x)
  "Returns the cube root of X."
  (assert (number? x) "X must be number")
  (copysign (pow (abs x) (/ 1.0 3.0)) x))

(defun expt (base power)
  "Returns BASE raised to POWER. An integer BASE with a non-negative integer
POWER gives an exact result, a bignum when it does not fit in an int; every
other case is the floating result of pow. Raising zero to zero is an error."
  (assert (and (number? base) (number? power)) "BASE and POWER must be numbers")
  (if (and (int? base) (int? power) (>= power 0))
      (if (and (= base 0) (= power 0))
          (assert nil "Cannot raise 0 to the power of 0")
          (let ((result 1)
                (factor base)
                (exponent power))
            ;; Exponentiation by squaring: one multiply per set bit, and a
            ;; square per halving, so 2^100 never goes through a float.
            (while (> exponent 0)
              (if (= (% exponent 2) 1)
                  (set result (* result factor)))
              (set exponent (/ exponent 2))
              (if (> exponent 0)
                  (set factor (* factor factor))))
            result))
      (pow base power)))

(defun isqrt (n)
  "Returns the integer square root of N: the largest integer whose square is at
most N. N must be a non-negative integer, and the result is exact for bignums."
  (assert (and (int? n) (>= n 0)) "N must be a non-negative integer")
  (if (= n 0)
      0
      ;; Newton's method with integer division. Y starts at or above the root
      ;; and decreases monotonically until it reaches the floor.
      (let ((x n)
            (y (/ (+ n 1) 2)))
        (while (< y x)
          (set x y)
          (set y (/ (+ x (/ n x)) 2)))
        x)))

(defun deg->rad (deg)
  "Convert degrees to radians."
  (assert (number? deg) "DEG must be number")
  (* deg (/ PI 180.0)))

(defun rad->deg (rad)
  "Convert radians to degrees."
  (assert (number? rad) "RAD must be number")
  (* rad (/ 180.0 PI)))

(defun trunc (x)
  "Truncates X toward zero and returns a float."
  (assert (number? x) "X must be number")
  (cond
    ((bignum? x) (float x))
    ((float? x)
     ;; Every float this large is already integral, and converting it to an
     ;; integer would overflow. NaN and the infinities pass through unchanged.
     (if (or (not (= x x)) (> x 9223372036854775807.0) (< x -9223372036854775808.0))
         x
         (copysign (float (int x)) x)))
    (else (float x))))

(defun signum (x)
  "-1 if X < 0, 0 if X = 0, 1 if X > 0"
  (assert (number? x) "X must be number")
  (cond
    ((< x 0) -1)
    ((= x 0)  0)
    ((> x 0)  1)))

(defun rem (a b)
  "Returns the remainder of A divided by B, truncated toward zero."
  (assert (and (number? a) (number? b)) "A and B must be numbers")
  (cond
    ((and (int? a) (int? b)) (% a b))
    ;; A finite number over an infinite divisor has a zero quotient.
    ((and (finite? a) (not (finite? b)) (or (> b 0.0) (< b 0.0))) (float a))
    (else (- a (* b (trunc (/ (float a) (float b))))))))

(defun mod (a b)
  "Returns the floored modulo of A by B; the sign follows B."
  (assert (and (number? a) (number? b)) "A and B must be numbers")
  (cond
    ((and (int? a) (int? b))
     (let ((r (% a b)))
       (if (or (= r 0) (= (signum r) (signum b))) r (+ r b))))
    ;; A finite number over an infinite divisor has a zero quotient.
    ((and (finite? a) (not (finite? b)) (or (> b 0.0) (< b 0.0))) (float a))
    (else (- a (* b (floor (/ (float a) (float b))))))))

(defun finite? (x)
  "Returns t when X is a number that is neither an infinity nor NaN."
  (and (number? x) (= (- x x) 0)))

(defun approx= (a b &optional (rel-tol 0.0000001) (abs-tol 0.000000001))
  "Returns t if A is approximately equal to B."
  (assert (and (number? a) (number? b)) "Both A and B must be numbers")
  (if (= a b)
      t
      ;; An infinity has no tolerance: only the exact comparison above can
      ;; decide it, and NaN is not equal even to itself.
      (if (and (finite? a) (finite? b))
          ;; A huge integer converts to an infinity, and so would its
          ;; tolerance, which would make everything approximately equal.
          (let ((fa (float a))
                (fb (float b)))
            (if (and (finite? fa) (finite? fb))
                (let ((diff (abs (- fa fb)))
                      (tolerance (max abs-tol (* rel-tol (max (abs fa) (abs fb))))))
                  (<= diff tolerance))
                nil))
          nil)))

(defun gcd (a b)
  "Returns the greatest common divisor of A and B."
  (assert (and (number? a) (number? b)) "A and B must be numbers")
  (let ((x (abs (if (bignum? a) a (int a))))
        (y (abs (if (bignum? b) b (int b)))))
    (if (= y 0)
        x
        (gcd y (% x y)))))

(defun lcm (a b)
  "Returns the least common multiple of A and B."
  (assert (and (number? a) (number? b)) "A and B must be numbers")
  (if (or (= a 0) (= b 0))
      0
      (abs (* (/ (if (bignum? a) a (int a)) (gcd a b))
              (if (bignum? b) b (int b))))))

(defun hypot (x y)
  "Returns sqrt(X^2 + Y^2) without intermediate overflow."
  (assert (and (number? x) (number? y)) "X and Y must be numbers")
  (let ((ax (abs (float x)))
        (ay (abs (float y))))
    (cond
      ((= ax 0.0) ay)
      ((= ay 0.0) ax)
      ;; NaN is not equal to itself. An infinity dominates it, otherwise NaN
      ;; propagates - and max/min cannot decide that, since NaN is unordered.
      ((not (= ax ax)) (if (and (> ay 0.0) (not (finite? ay))) ay ax))
      ((not (= ay ay)) (if (and (> ax 0.0) (not (finite? ax))) ax ay))
      (t
       (let ((max-val (max ax ay))
             (min-val (min ax ay)))
         (if (finite? max-val)
             (let ((ratio (/ min-val max-val)))
               (* max-val (sqrt (+ 1.0 (* ratio ratio)))))
             max-val))))))
(defun lerp (a b t-val)
  "Linearly interpolates between A and B by T-VAL."
  (assert (and (number? a) (number? b) (number? t-val)) "All arguments must be numbers")
  (let ((ft (* 1.0 t-val)))
    (+ (* (- 1.0 ft) a) (* ft b))))

(defconst float= approx=)

(defun frac? (x)
  "Checks if X has fractional part."
  (if (float? x)
      ;; Exact: a tolerance would call 1e-10 a whole number.
      (not (= x (trunc x)))
      nil))

(defun natural? (x)
  "Checks if X is natural number."
  (if (number? x)
      (and (not (frac? x)) (>= x 0))
      nil))

;; Trigonometry

(defun tan (x)
  (assert (number? x) "X must be number")
  (/ (sin x) (cos x)))

(defun cot (x)
  (assert (number? x) "X must be number")
  (/ 1.0 (tan x)))

(defun sec (x)
  (assert (number? x) "X must be number")
  (/ 1.0 (cos x)))

(defun csc (x)
  (assert (number? x) "X must be number")
  (/ 1.0 (sin x)))

(defun asin (x)
  (assert (and (number? x) (<= (abs x) 1.0)) "X must be in range [-1, 1]")
  (atan2 x (sqrt (- 1.0 (* x x)))))

(defun acos (x)
  (assert (and (number? x) (<= (abs x) 1.0)) "X must be in range [-1, 1]")
  (atan2 (sqrt (- 1.0 (* x x))) x))

(defun atan (x)
  (assert (number? x) "X must be number")
  (atan2 x 1.0))

(defun acot (x)
  (assert (number? x) "X must be number")
  (atan2 1.0 x))

(defun asec (x)
  (assert (and (number? x) (>= (abs x) 1.0)) "X must satisfy |x| >= 1")
  (acos (/ 1.0 x)))

(defun acsc (x)
  (assert (and (number? x) (>= (abs x) 1.0)) "X must satisfy |x| >= 1")
  (asin (/ 1.0 x)))

(defun sinh (x)
  (assert (number? x) "X must be number")
  (let ((ax (abs (float x))))
    (cond
      ;; Subtracting the exponentials cancels for tiny X.
      ((< ax 0.001)
       (let ((xx (* ax ax)))
         (* (float x) (+ 1.0 (* xx (+ (/ 1.0 6.0) (/ xx 120.0)))))))
      ;; Halving before the product keeps a representable result finite.
      ((> ax 40.0)
       (let ((e (exp (/ ax 2.0))))
         (copysign (* (/ e 2.0) e) x)))
      (else (/ (- (exp x) (exp (- x))) 2)))))

(defun cosh (x)
  (assert (number? x) "X must be number")
  (if (> (abs x) 40.0)
      (let ((e (exp (/ (abs (float x)) 2.0))))
        (* (/ e 2.0) e))
      (/ (+ (exp x) (exp (- x))) 2)))

(defun tanh (x)
  (assert (number? x) "X must be number")
  ;; sinh and cosh overflow to infinity for large X, and inf / inf is NaN,
  ;; while the true result is 1 (or -1) to full precision.
  (if (> (abs x) 40.0)
      (copysign 1.0 x)
      (/ (sinh x) (cosh x))))

(defun coth (x)
  (assert (and (number? x) (not (= x 0))) "X must be non-zero number")
  ;; cosh and sinh both overflow to infinity for large X.
  (if (> (abs x) 40.0)
      (copysign 1.0 x)
      (/ (cosh x) (sinh x))))

(defun sech (x)
  (assert (number? x) "X must be number")
  (if (> (abs x) 40.0)
      (let ((e (exp (/ (- (abs (float x))) 2.0))))
        (* (* 2.0 e) e))
      (/ 1.0 (cosh x))))

(defun csch (x)
  (assert (number? x) "X must be number")
  (if (> (abs x) 40.0)
      (let ((e (exp (/ (- (abs (float x))) 2.0))))
        (copysign (* (* 2.0 e) e) x))
      (/ 1.0 (sinh x))))

(defun asinh (x)
  (assert (number? x) "X must be number")
  ;; The formula cancels for negative X (x + sqrt(x^2+1) loses all precision),
  ;; so it is only used on the positive side and mirrored by oddness. NaN is
  ;; neither positive nor negative, so it is passed through before the
  ;; comparisons: recursing on it would never terminate.
  (if (not (finite? x))
      x
      (if (< x 0)
          (- (asinh (- x)))
          (cond
            ;; log(1 + x) keeps no significant digit of a tiny X.
            ((< x 0.001)
             (let ((xx (* x x)))
               (* (float x) (- 1.0 (* xx (- (/ 1.0 6.0) (* xx (/ 3.0 40.0))))))))
            ;; x * x overflows for huge X, where the result is log(2x). The
            ;; threshold is written out because the reader has no exponent syntax.
            ((> x 1000000000000000000.0) (+ (log x) (log 2.0)))
            (else (log (+ x (sqrt (+ (* x x) 1)))))))))

(defun acosh (x)
  (assert (and (number? x) (or (not (finite? x)) (>= x 1))) "X must be >= 1")
  ;; NaN and negative infinity are outside the real domain; positive infinity
  ;; is its own result. The comparisons above cannot decide either, so they are
  ;; handled before the formula.
  (if (not (finite? x))
      (if (> x 0) x (/ 0.0 0.0))
      ;; x * x overflows for huge X, where the result is log(2x).
      (if (> x 1000000000000000000.0)
          (+ (log x) (log 2.0))
          (log (+ x (sqrt (- (* x x) 1)))))))

(defun atanh (x)
  (assert (and (number? x) (or (not (finite? x)) (< (abs x) 1.0)))
          "X must be in range (-1, 1)")
  ;; An infinity is outside the domain and NaN is unordered; both are NaN.
  (if (not (finite? x))
      (/ 0.0 0.0)
      (if (< (abs x) 0.001)
          ;; log(1 + 2x) keeps no significant digit of a tiny X.
          (let ((xx (* x x)))
            (* (float x) (+ 1.0 (* xx (+ (/ 1.0 3.0) (* xx (+ (/ 1.0 5.0) (/ xx 7.0))))))))
          (* 0.5 (log (/ (+ 1 x) (- 1 x)))))))

(defun acoth (x)
  (assert (and (number? x) (or (not (finite? x)) (> (abs x) 1.0)))
          "X must satisfy |x| > 1")
  ;; The reciprocal of an infinity is a zero (the true limit), and of NaN is
  ;; NaN; neither reaches the logarithm below.
  (if (not (finite? x))
      (/ 1.0 x)
      ;; (x+1)/(x-1) rounds to 1 for huge X; the reciprocal form stays accurate.
      (atanh (/ 1.0 x))))

(defun asech (x)
  (assert (and (number? x) (or (not (finite? x)) (and (> x 0) (<= x 1))))
          "X must be in range (0, 1]")
  ;; The reciprocal of positive infinity is zero; the other non-finite inputs
  ;; are outside the domain and produce NaN.
  (if (not (finite? x))
      (if (> x 0) (/ 1.0 x) (/ 0.0 0.0))
      (if (> x 0.5)
          ;; Factoring 1-x^2 avoids cancellation near one.
          (atanh (sqrt (* (- 1.0 x) (+ 1.0 x))))
          (- (log (+ 1.0 (sqrt (- 1.0 (* x x))))) (log x)))))

(defun acsch (x)
  (assert (and (number? x) (not (= x 0))) "X must be non-zero number")
  ;; The reciprocal of an infinity is a signed zero, and NaN stays NaN.
  (if (not (finite? x))
      (if (= x x) (copysign 0.0 x) x)
      ;; A tiny reciprocal overflows even though its logarithm remains finite.
      (if (< (abs x) 0.000000000000000001)
          (copysign (- (log 2.0) (log (abs x))) x)
          (asinh (/ 1.0 x)))))
