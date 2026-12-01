import os
import time
import subprocess
import threading
from concurrent.futures import ThreadPoolExecutor, as_completed

# ==============================================================================
# CONFIGURAÇÕES (PC 2: SA + GUIDE-SA)
# ==============================================================================
EXECUTABLE = "./steiner_forest"
DATA_DIR = "../../../data"
INSTANCES_FILE = "instances_to_test.txt"

ITERATIONS = "20"          # Mesmo limite de iterações do multi-start para todos
RUNS_PER_INSTANCE = 5      # 5 execuções por instância
TIME_LIMIT_SECONDS = 60.0  # Limite de tempo por execução (em segundos)

# Quantidade de processos em paralelo neste PC (deixe 1-2 núcleos livres)
MAX_WORKERS = max(1, (os.cpu_count() or 2) - 1)

# Algoritmos e suas respectivas pastas de saída
ALGORITHMS = [
    {'name': 'SA', 'flag': '--SA', 'res_dir': 'sa_res', 'rapid': True, 'alpha': None},
    {'name': 'GUIDE-SA', 'flag': '--GUIDE-SA', 'res_dir': 'guide_sa_res', 'rapid': True, 'alpha': None},
]

print_lock = threading.Lock()


def load_instances(txt_path):
    instances = []
    if not os.path.exists(txt_path):
        print(f"[ERRO] Arquivo de instâncias não encontrado: {txt_path}")
        return instances

    with open(txt_path, "r", encoding="utf-8") as f:
        for line in f:
            name = line.strip()
            if name and not name.startswith("#"):
                instances.append(name)
    return instances


def get_instances_paths(base_dir, target_instances):
    paths = {}
    for root, _, files in os.walk(base_dir):
        for file in files:
            if file in target_instances:
                paths[file] = os.path.join(root, file)
    return paths


def run_instance(algo_cfg, instance_name, stp_path):
    algo_name = algo_cfg["name"]
    flag = algo_cfg["flag"]
    res_dir = algo_cfg["res_dir"]
    use_rapid = algo_cfg["rapid"]
    alpha = algo_cfg["alpha"]

    os.makedirs(res_dir, exist_ok=True)
    out_filepath = os.path.join(res_dir, f"{instance_name}.out")

    command = [EXECUTABLE, "-f", stp_path, flag, "-i", ITERATIONS]
    if use_rapid:
        command.append("-r")
    else:
        command.extend(["-a", alpha])

    t0 = time.perf_counter()
    timeouts = 0

    with open(out_filepath, "w", encoding="utf-8") as f_out:
        for run_idx in range(RUNS_PER_INSTANCE):
            f_out.write(f"--- RUN {run_idx + 1}/{RUNS_PER_INSTANCE} ---\n")
            try:
                result = subprocess.run(
                    command,
                    capture_output=True,
                    text=True,
                    timeout=TIME_LIMIT_SECONDS,
                )
                f_out.write(result.stdout or "")
                if result.returncode != 0 and result.stderr:
                    f_out.write(f"[STDERR] {result.stderr}\n")
            except subprocess.TimeoutExpired as e:
                timeouts += 1
                output_str = (
                    e.stdout.decode("utf-8", errors="ignore")
                    if isinstance(e.stdout, bytes)
                    else (e.stdout or "")
                )
                f_out.write(output_str)
            f_out.write("\n")

    elapsed = time.perf_counter() - t0
    return algo_name, instance_name, elapsed, timeouts


def main():
    instances = load_instances(INSTANCES_FILE)
    if not instances:
        return

    instances_paths = get_instances_paths(DATA_DIR, set(instances))

    missing = [inst for inst in instances if inst not in instances_paths]
    if missing:
        print(f"[AVISO] {len(missing)} instância(s) não encontrada(s) em {DATA_DIR}:")
        for m in missing[:10]:
            print(f"  - {m}")
        if len(missing) > 10:
            print(f"  ... e mais {len(missing) - 10}")

    # Cria as pastas próprias de saída para cada algoritmo
    for cfg in ALGORITHMS:
        os.makedirs(cfg["res_dir"], exist_ok=True)

    # Intercala algoritmos por instância para balancear a carga nos núcleos
    tasks = []
    for instance_name in instances:
        stp_path = instances_paths.get(instance_name)
        if not stp_path:
            continue
        for cfg in ALGORITHMS:
            tasks.append((cfg, instance_name, stp_path))

    total_tasks = len(tasks)
    print(
        f"Iniciando {total_tasks} tarefas ({len(ALGORITHMS)} algoritmos x "
        f"{len(instances) - len(missing)} instâncias x {RUNS_PER_INSTANCE} runs) "
        f"com MAX_WORKERS={MAX_WORKERS}, ITERATIONS={ITERATIONS}, "
        f"TIME_LIMIT={TIME_LIMIT_SECONDS}s"
    )

    start_all = time.perf_counter()
    completed = 0

    with ThreadPoolExecutor(max_workers=MAX_WORKERS) as executor:
        futures = [
            executor.submit(run_instance, cfg, inst, path)
            for cfg, inst, path in tasks
        ]

        for future in as_completed(futures):
            completed += 1
            try:
                algo_name, inst_name, elapsed, timeouts = future.result()
                to_info = f" | timeouts={timeouts}" if timeouts else ""
                with print_lock:
                    print(
                        f"[{completed:3d}/{total_tasks}] {algo_name:8s} | "
                        f"{inst_name:16s} | {elapsed:6.2f}s{to_info}"
                    )
            except Exception as exc:
                with print_lock:
                    print(f"[{completed:3d}/{total_tasks}] [ERRO] {exc}")

    total_elapsed = time.perf_counter() - start_all
    print(f"Concluído em {total_elapsed / 60.0:.2f} minutos.")


if __name__ == "__main__":
    main()
