# Sourced by every bash step of a job (through BASH_ENV): keep a copy of the
# step's output so the job's last step can post it as an annotation, which
# unlike the raw log is readable without repository rights.
exec > >(tee -a "$RUNNER_TEMP/steps.log") 2>&1
