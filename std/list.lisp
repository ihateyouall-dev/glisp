;;; list.lisp - List accessors and operations

(defun list (&rest args)
  "Returns ARGS as a list. Collection arguments are copied, because a call binds
copies; array, vector and cons share their arguments."
  args)

(defun first (x)
  "Returns the first element of X."
  (car x))

(defun last (x)
  "Returns the last element of X. Linear in the list length."
  (if (nil? x)
      nil
      (nth x (1- (len x)))))

(defun caar (x)
  (car (car x)))

(defun cadr (x)
  (car (cdr x)))

(defun cdar (x)
  (cdr (car x)))

(defun cddr (x)
  (cdr (cdr x)))

(defun caddr (x)
  (car (cdr (cdr x))))

(defun reverse (lst)
  "Returns a new list with the elements of LST in reverse order."
  (let ((acc nil))
    (while lst
      (set acc (cons (car lst) acc))
      (set lst (cdr lst)))
    acc))

(defun append (a b)
  "Returns the concatenation of lists A and B."
  (let ((rev (reverse a))
        (acc b))
    (while rev
      (set acc (cons (car rev) acc))
      (set rev (cdr rev)))
    acc))

(defun member (item lst)
  "Returns the sublist starting at ITEM, or nil when ITEM is absent."
  (let ((cur lst))
    (while (and cur (not (= (car cur) item)))
      (set cur (cdr cur)))
    cur))

(defun take (lst count)
  "Returns the first COUNT elements of LST as a new list."
  (assert (int? count) "COUNT must be integer")
  (let ((acc nil)
        (cur lst)
        (i 0))
    ;; CUR is tested directly: nil is the only false value, and wrapping the
    ;; test in a Lisp function would deep-copy the remaining list every step.
    (while (and (< i count) cur)
      (set acc (cons (car cur) acc))
      (set cur (cdr cur))
      (set i (+ i 1)))
    (reverse acc)))

(defun drop (lst count)
  "Returns LST without its first COUNT elements, sharing the remaining cells."
  (assert (int? count) "COUNT must be integer")
  (let ((cur lst)
        (i 0))
    (while (and (< i count) cur)
      (set cur (cdr cur))
      (set i (+ i 1)))
    cur))

(defun zip (a b)
  "Returns a list of two-element lists from A and B, stopping at the shorter one."
  (let ((acc nil))
    (if (= (typeof a) list-t)
        (let ((cur a))
          (while (= (typeof cur) list-t)
            (set cur (cdr cur)))
          (if cur
              (assert nil "zip: arguments must be proper lists"))))
    (if (= (typeof b) list-t)
        (let ((cur b))
          (while (= (typeof cur) list-t)
            (set cur (cdr cur)))
          (if cur
              (assert nil "zip: arguments must be proper lists"))))
    (cond
      ((and (or (= (typeof a) nil-t) (= (typeof a) list-t))
            (or (= (typeof b) nil-t) (= (typeof b) list-t)))
       (while (and a b)
         (set acc (cons (list (car a) (car b)) acc))
         (set a (cdr a))
         (set b (cdr b)))
       (if (or (and a (not (= (typeof a) list-t)))
               (and b (not (= (typeof b) list-t))))
           (assert nil "zip: arguments must be proper lists")))
      ((= (typeof a) list-t)
       ;; Walk a list directly so mixing a list with an indexed collection stays
       ;; linear instead of calling nth on every successive list position.
       (let ((n (len b))
             (i 0))
         (while (and (< i n) a)
           (set acc (cons (list (car a) (nth b i)) acc))
           (set a (cdr a))
           (set i (+ i 1)))
         (if (and a (not (= (typeof a) list-t)))
             (assert nil "zip: arguments must be proper lists"))))
      ((= (typeof b) list-t)
       ;; Walk a list directly so mixing a list with an indexed collection stays
       ;; linear instead of calling nth on every successive list position.
       (let ((n (len a))
             (i 0))
         (while (and (< i n) b)
           (set acc (cons (list (nth a i) (car b)) acc))
           (set b (cdr b))
           (set i (+ i 1)))
         (if (and b (not (= (typeof b) list-t)))
             (assert nil "zip: arguments must be proper lists"))))
      (else
       ;; Arrays and vectors are walked by index.
       (let ((n (if (< (len a) (len b)) (len a) (len b)))
             (i 0))
         (while (< i n)
           (set acc (cons (list (nth a i) (nth b i)) acc))
           (set i (+ i 1))))))
    (reverse acc)))

(defun flatten (x)
  "Returns a flat list of the atoms in X, descending into nested lists."
  (let ((acc nil)
        (pending (list x)))
    ;; nil is the empty list here, so (flatten nil) is nil, not (nil).
    (while pending
      (let ((cur (car pending)))
        (set pending (cdr pending))
        ;; A type test compares typeids: list?, instanceof? and nil? are Lisp
        ;; functions, and every Lisp call deep-copies its argument, which is
        ;; quadratic over the successive suffixes.
        (cond
          ((= (typeof cur) list-t)
           ;; Push the elements in order without copying CUR: append would
           ;; deep-copy it as an argument.
           (let ((rev nil))
             (while (= (typeof cur) list-t)
               (set rev (cons (car cur) rev))
               (set cur (cdr cur)))
             ;; An improper tail is an atom, not a terminator: queue it after
             ;; the elements so it is flattened like any other value.
             (if cur
                 (set pending (cons cur pending)))
             (while rev
               (set pending (cons (car rev) pending))
               (set rev (cdr rev)))))
          ((nil? cur) nil)
          (else (set acc (cons cur acc))))))
    (reverse acc)))

(defun assoc (key alist)
  "Returns the first pair in ALIST whose car is KEY, or nil when there is none."
  (let ((cur alist)
        (found nil))
    ;; Entries that are not cons cells (nil, atoms) are skipped, as in Emacs.
    (while (and cur (nil? found))
      (let ((e (car cur)))
        (if (and (= (typeof e) list-t) (= (car e) key))
            (set found e)))
      (set cur (cdr cur)))
    found))

(defun alist-get (key alist &optional default)
  "Returns the value paired with KEY in ALIST, or DEFAULT when KEY is absent."
  (let ((pair (assoc key alist)))
    (if (nil? pair)
        default
        (cdr pair))))

(defun alist-delete (key alist)
  "Returns ALIST without the pairs whose car is KEY."
  (let ((acc nil)
        (cur alist))
    (while cur
      ;; Non-pair entries are kept unchanged instead of crashing on car.
      (let ((e (car cur)))
        (if (not (and (= (typeof e) list-t) (= (car e) key)))
            (set acc (cons e acc))))
      (set cur (cdr cur)))
    (reverse acc)))
