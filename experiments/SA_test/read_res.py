import re
from pathlib import Path
import numpy as np
import pandas as pd

# ==============================================================================
# 1. CONFIGURAÇÃO DAS PASTAS E FATORES DO PROJETO 2^2
# ==============================================================================
BASE_DIR = Path(".")  # Pasta onde estão os 8 diretórios e o CSV de clusters
CLUSTERS_FILE = BASE_DIR / "embeddings_and_clusters_100_vicreg.csv"

FOLDER_CONFIG = [
    # (pasta, algoritmo, fator_A_meta, fator_B_guide, offset_run)
    ("grasp_res_5",        "GRASP",       "GRASP", 0, 0),
    ("grasp_res_10",       "GRASP",       "GRASP", 0, 5),
    ("guide_grasp_res_5",  "GUIDE-GRASP", "GRASP", 1, 0),
    ("guide_grasp_res_10", "GUIDE-GRASP", "GRASP", 1, 5),
    ("sa_res_5",           "SA",          "SA",    0, 0),
    ("sa_res_10",          "SA",          "SA",    0, 5),
    ("guide_sa_res_5",     "GUIDE-SA",    "SA",    1, 0),
    ("guide_sa_res_10",    "GUIDE-SA",    "SA",    1, 5),
]

RUN_RE = re.compile(r"^---\s*RUN\s+(\d+)/(\d+)\s*---$")


def parse_out_metrics(filepath: Path, run_offset: int):
    """Extrai custo final e tempo até a melhor solução (Time-to-Best) de cada run."""
    runs = {}
    cur_run = None

    with filepath.open("r", encoding="utf-8") as f:
        for line in f:
            line = line.strip()
            if not line:
                continue
            m = RUN_RE.match(line)
            if m:
                cur_run = int(m.group(1))
                runs[cur_run] = []
            elif cur_run is not None:
                _, t, c = line.split()
                runs[cur_run].append((float(t), float(c) if "." in c else int(c)))

    results = []
    for local_run in sorted(runs):
        traj = runs[local_run]
        if not traj:
            continue
        custo_final = traj[-1][1]
        tempo_ate_melhor_ms = next(t for t, c in traj if c == custo_final)
        results.append({
            "run": local_run + run_offset,
            "custo_final": custo_final,
            "tempo_ate_melhor_ms": tempo_ate_melhor_ms,
        })
    return results


# ==============================================================================
# 2. CONSOLIDAÇÃO DAS 4.000 EXECUÇÕES
# ==============================================================================
rows = []
for folder, alg, meta, guide, offset in FOLDER_CONFIG:
    for out_file in sorted((BASE_DIR / folder).glob("*.out")):
        instancia = out_file.stem.strip()  # Remove '.out' -> ex: 'ER-001.stp'
        for r in parse_out_metrics(out_file, offset):
            rows.append({
                "instancia": instancia,
                "algoritmo": alg,
                "fator_A_meta": meta,     # GRASP vs SA
                "fator_B_guide": guide,   # 0 = Sem GUIDE, 1 = Com GUIDE
                "run": r["run"],          # 1 a 10
                "custo_final": r["custo_final"],
                "tempo_ate_melhor_ms": r["tempo_ate_melhor_ms"],
            })

df = pd.DataFrame(rows).sort_values(["instancia", "algoritmo", "run"]).reset_index(drop=True)

# ==============================================================================
# 3. MÉTRICAS NORMALIZADAS (RPD E LOG10 TEMPO) + AGREGAÇÃO (400 LINHAS)
# ==============================================================================
melhor_por_inst = df.groupby("instancia")["custo_final"].transform("min")
df["rpd"] = 100.0 * (df["custo_final"] - melhor_por_inst) / melhor_por_inst
df["log10_tempo"] = np.log10(np.maximum(df["tempo_ate_melhor_ms"], 1e-3))

df_medias = (
    df.groupby(["instancia", "algoritmo", "fator_A_meta", "fator_B_guide"], as_index=False)
    .agg(
        custo_medio=("custo_final", "mean"),
        custo_min=("custo_final", "min"),
        rpd_medio=("rpd", "mean"),
        rpd_std=("rpd", "std"),
        tempo_medio_ms=("tempo_ate_melhor_ms", "mean"),
        log10_tempo_medio=("log10_tempo", "mean"),
    )
)

# ==============================================================================
# 4. JUNÇÃO CORRIGIDA COM OS CLUSTERS DA GNN (AUTO-DETECÇÃO DE ';' OU ',')
# ==============================================================================
if not CLUSTERS_FILE.exists():
    raise FileNotFoundError(f"Arquivo de clusters não encontrado: {CLUSTERS_FILE}")

df_clusters = pd.read_csv(CLUSTERS_FILE, sep=None, engine="python")
df_clusters.columns = df_clusters.columns.str.strip()

col_inst = "Instance" if "Instance" in df_clusters.columns else df_clusters.columns[0]
df_clusters[col_inst] = df_clusters[col_inst].astype(str).str.strip()

# Mantém metadados e clusters (K10, K15, K20, UMAP, Eval_Fold), descartando emb_00..63
cols_meta = [c for c in df_clusters.columns if not c.startswith("emb_")]

df = df.merge(df_clusters[cols_meta], left_on="instancia", right_on=col_inst, how="left")
df_medias = df_medias.merge(df_clusters[cols_meta], left_on="instancia", right_on=col_inst, how="left")

if col_inst != "instancia":
    df = df.drop(columns=[col_inst])
    df_medias = df_medias.drop(columns=[col_inst])

# ==============================================================================
# 5. VALIDAÇÃO DE INTEGRIDADE E EXPORTAÇÃO
# ==============================================================================
assert len(df) == 4000, f"Esperado 4000 linhas, encontrado {len(df)}"
assert len(df_medias) == 400, f"Esperado 400 linhas, encontrado {len(df_medias)}"
assert df_medias["GNN_VICReg_K10"].isnull().sum() == 0, "Falha no merge: existem instâncias sem cluster!"

df.to_csv(BASE_DIR / "dados_anova_4000_runs.csv", index=False)
df_medias.to_csv(BASE_DIR / "dados_anova_400_medias.csv", index=False)

print(f"OK! Shapes finais -> 4000 runs: {df.shape} | 400 médias: {df_medias.shape} | Nulos: 0")
