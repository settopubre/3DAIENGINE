#include "vector3d.h"
#include "graph_engine.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <dirent.h>
#include <sys/stat.h>
#include <omp.h>

Graph3D* graph3d_create(void) {
    Graph3D* graph = (Graph3D*)malloc(sizeof(Graph3D));
    if (!graph) return NULL;
    graph->node_count = 0;
    graph->nodes = NULL;
    graph->distance_matrix = NULL;
    graph->adjacency_matrix = NULL;
    graph->sigma = 1.0;
    graph->threshold = 0.1;
    graph->k_nearest = 5;
    return graph;
}

void graph3d_destroy(Graph3D* graph) {
    if (!graph) return;
    if (graph->nodes) {
        free(graph->nodes);
        graph->nodes = NULL;
    }
    if (graph->distance_matrix) {
        for (int i = 0; i < graph->node_count; i++) {
            if (graph->distance_matrix[i]) {
                free(graph->distance_matrix[i]);
            }
        }
        free(graph->distance_matrix);
        graph->distance_matrix = NULL;
    }
    if (graph->adjacency_matrix) {
        for (int i = 0; i < graph->node_count; i++) {
            if (graph->adjacency_matrix[i]) {
                free(graph->adjacency_matrix[i]);
            }
        }
        free(graph->adjacency_matrix);
        graph->adjacency_matrix = NULL;
    }
    free(graph);
}

static int parse_node_file(const char* filepath, Vec3* out_vec, int id) {
    DEFER_FILE(fp) = fopen(filepath, "r");
    if (!fp) {
        fprintf(stderr, "ERROR: Cannot open %s\n", filepath);
        return 0;
    }
    double x, y, z;
    if (fscanf(fp, "%lf %lf %lf", &x, &y, &z) != 3) {
        fprintf(stderr, "ERROR: Invalid format in %s (expected: x y z)\n", filepath);
        return 0;
    }
    *out_vec = vec3_create(x, y, z);
    out_vec->id = id;
    return 1;
}

static int is_node_file(const char* name) {
    if (strncmp(name, "node_", 5) != 0) return 0;
    const char* ext = strrchr(name, '.');
    if (!ext) return 0;
    if (strcmp(ext, ".dat") != 0) return 0;
    return 1;
}

static int count_node_files(const char* dir_path) {
    DEFER_DIR(dir) = opendir(dir_path);
    if (!dir) {
        fprintf(stderr, "ERROR: Cannot open directory %s\n", dir_path);
        return -1;
    }
    int count = 0;
    struct dirent* entry;
    while ((entry = readdir(dir)) != NULL) {
        if (is_node_file(entry->d_name)) {
            count++;
        }
    }
    return count;
}

int graph3d_load_nodes_from_flat_dir(Graph3D* graph, const char* dir_path) {
    if (!graph || !dir_path) return 0;
    int file_count = count_node_files(dir_path);
    if (file_count <= 0) {
        fprintf(stderr, "ERROR: No node_*.dat files found in %s\n", dir_path);
        return 0;
    }
    printf("  Found %d node files\n", file_count);
    graph->node_count = file_count;
    graph->nodes = (Vec3*)malloc(file_count * sizeof(Vec3));
    if (!graph->nodes) {
        fprintf(stderr, "ERROR: Memory allocation failed\n");
        return 0;
    }
    DEFER_DIR(dir) = opendir(dir_path);
    if (!dir) {
        fprintf(stderr, "ERROR: Cannot open directory %s\n", dir_path);
        return 0;
    }
    int loaded = 0;
    struct dirent* entry;
    char filepath[1024];
    while ((entry = readdir(dir)) != NULL && loaded < file_count) {
        if (!is_node_file(entry->d_name)) continue;
        snprintf(filepath, sizeof(filepath), "%s/%s", dir_path, entry->d_name);
        if (parse_node_file(filepath, &graph->nodes[loaded], loaded)) {
            loaded++;
        }
    }
    graph->node_count = loaded;
    printf("  Successfully loaded %d nodes\n", loaded);
    return 1;
}

int graph3d_compute_distance_matrix(Graph3D* graph) {
    if (!graph || graph->node_count == 0) return 0;
    int n = graph->node_count;
    graph->distance_matrix = (double**)malloc(n * sizeof(double*));
    if (!graph->distance_matrix) return 0;
    for (int i = 0; i < n; i++) {
        graph->distance_matrix[i] = (double*)malloc(n * sizeof(double));
        if (!graph->distance_matrix[i]) return 0;
    }
    
    #pragma omp parallel for schedule(dynamic)
    for (int i = 0; i < n; i++) {
        graph->distance_matrix[i][i] = 0.0;
        for (int j = i + 1; j < n; j++) {
            double dist = vec3_distance(&graph->nodes[i], &graph->nodes[j]);
            graph->distance_matrix[i][j] = dist;
            graph->distance_matrix[j][i] = dist;
        }
    }
    
    printf("  [OPENMP] Threads active: %d\n", omp_get_max_threads());
    printf("  Distance matrix computed: %dx%d\n", n, n);
    return 1;
}

int graph3d_compute_gaussian_adjacency(Graph3D* graph) {
    if (!graph || !graph->distance_matrix || graph->node_count == 0) return 0;
    int n = graph->node_count;
    graph->adjacency_matrix = (double**)malloc(n * sizeof(double*));
    if (!graph->adjacency_matrix) return 0;
    for (int i = 0; i < n; i++) {
        graph->adjacency_matrix[i] = (double*)calloc(n, sizeof(double));
        if (!graph->adjacency_matrix[i]) return 0;
    }
    double sigma_sq_2 = 2.0 * graph->sigma * graph->sigma;
    for (int i = 0; i < n; i++) {
        for (int j = i + 1; j < n; j++) {
            double d = graph->distance_matrix[i][j];
            double w = exp(-(d * d) / sigma_sq_2);
            if (w >= graph->threshold) {
                graph->adjacency_matrix[i][j] = w;
                graph->adjacency_matrix[j][i] = w;
            }
        }
    }
    int edge_count = 0;
    for (int i = 0; i < n; i++) {
        for (int j = i + 1; j < n; j++) {
            if (graph->adjacency_matrix[i][j] > 0.0) edge_count++;
        }
    }
    printf("  Gaussian adjacency: %d edges (sigma=%.3f, threshold=%.3f)\n", 
           edge_count, graph->sigma, graph->threshold);
    return 1;
}

int graph3d_export_distance_matrix_csv(const Graph3D* graph, const char* filename) {
    if (!graph || !graph->distance_matrix || !filename) return 0;
    DEFER_FILE(fp) = fopen(filename, "w");
    if (!fp) {
        fprintf(stderr, "ERROR: Cannot create %s\n", filename);
        return 0;
    }
    int n = graph->node_count;
    for (int i = 0; i < n; i++) {
        for (int j = 0; j < n; j++) {
            fprintf(fp, "%.6f", graph->distance_matrix[i][j]);
            if (j < n - 1) fprintf(fp, ",");
        }
        fprintf(fp, "\n");
    }
    printf("  Exported: %s\n", filename);
    return 1;
}

int graph3d_export_adjacency_matrix_csv(const Graph3D* graph, const char* filename) {
    if (!graph || !graph->adjacency_matrix || !filename) return 0;
    DEFER_FILE(fp) = fopen(filename, "w");
    if (!fp) {
        fprintf(stderr, "ERROR: Cannot create %s\n", filename);
        return 0;
    }
    int n = graph->node_count;
    for (int i = 0; i < n; i++) {
        for (int j = 0; j < n; j++) {
            fprintf(fp, "%.6f", graph->adjacency_matrix[i][j]);
            if (j < n - 1) fprintf(fp, ",");
        }
        fprintf(fp, "\n");
    }
    printf("  Exported: %s\n", filename);
    return 1;
}

int graph3d_export_node_positions_csv(const Graph3D* graph, const char* filename) {
    if (!graph || !graph->nodes || !filename) return 0;
    DEFER_FILE(fp) = fopen(filename, "w");
    if (!fp) {
        fprintf(stderr, "ERROR: Cannot create %s\n", filename);
        return 0;
    }
    fprintf(fp, "id,x,y,z\n");
    for (int i = 0; i < graph->node_count; i++) {
        fprintf(fp, "%d,%.6f,%.6f,%.6f\n", 
                graph->nodes[i].id, 
                graph->nodes[i].x, 
                graph->nodes[i].y, 
                graph->nodes[i].z);
    }
    printf("  Exported: %s\n", filename);
    return 1;
}

int graph3d_export_obj(const Graph3D* graph, const char* filename) {
    if (!graph || !graph->nodes || !filename) return 0;
    DEFER_FILE(fp) = fopen(filename, "w");
    if (!fp) {
        fprintf(stderr, "ERROR: Cannot create %s\n", filename);
        return 0;
    }
    
    int edge_count = 0;
    for (int i = 0; i < graph->node_count; i++) {
        for (int j = i + 1; j < graph->node_count; j++) {
            if (graph->adjacency_matrix && graph->adjacency_matrix[i][j] > 0.0) edge_count++;
        }
    }
    
    fprintf(fp, "# 3DAI Engine - Robot Spatial Graph | Nodes: %d | Edges: %d\n", graph->node_count, edge_count);
    
    for (int i = 0; i < graph->node_count; i++) {
        fprintf(fp, "v %.6f %.6f %.6f\n", graph->nodes[i].x, graph->nodes[i].y, graph->nodes[i].z);
    }
    
    if (graph->adjacency_matrix) {
        for (int i = 0; i < graph->node_count; i++) {
            for (int j = i + 1; j < graph->node_count; j++) {
                if (graph->adjacency_matrix[i][j] > 0.0) {
                    fprintf(fp, "l %d %d\n", i + 1, j + 1);
                }
            }
        }
    }
    
    printf("  Exported: %s\n", filename);
    return 1;
}

int graph3d_export_edges_json(const Graph3D* graph, const char* filename) {
    if (!graph || !graph->adjacency_matrix || !graph->distance_matrix || !filename) return 0;
    DEFER_FILE(fp) = fopen(filename, "w");
    if (!fp) {
        fprintf(stderr, "ERROR: Cannot create %s\n", filename);
        return 0;
    }
    
    fprintf(fp, "[\n");
    int first = 1;
    for (int i = 0; i < graph->node_count; i++) {
        for (int j = i + 1; j < graph->node_count; j++) {
            if (graph->adjacency_matrix[i][j] > 0.0) {
                if (!first) fprintf(fp, ",\n");
                fprintf(fp, "  {\"src\":%d,\"dst\":%d,\"weight\":%.6f,\"dist\":%.6f}",
                        i, j, graph->adjacency_matrix[i][j], graph->distance_matrix[i][j]);
                first = 0;
            }
        }
    }
    fprintf(fp, "\n]\n");
    
    printf("  Exported: %s\n", filename);
    return 1;
}

int graph3d_export_metadata_csv(const Graph3D* graph, const char* filename) {
    if (!graph || !graph->nodes || !filename) return 0;
    DEFER_FILE(fp) = fopen(filename, "w");
    if (!fp) {
        fprintf(stderr, "ERROR: Cannot create %s\n", filename);
        return 0;
    }
    
    fprintf(fp, "id,x,y,z,degree,avg_weight\n");
    for (int i = 0; i < graph->node_count; i++) {
        int degree = 0;
        double weight_sum = 0.0;
        if (graph->adjacency_matrix) {
            for (int j = 0; j < graph->node_count; j++) {
                if (graph->adjacency_matrix[i][j] > 0.0) {
                    degree++;
                    weight_sum += graph->adjacency_matrix[i][j];
                }
            }
        }
        double avg_weight = (degree > 0) ? weight_sum / degree : 0.0;
        fprintf(fp, "%d,%.6f,%.6f,%.6f,%d,%.6f\n",
                graph->nodes[i].id,
                graph->nodes[i].x,
                graph->nodes[i].y,
                graph->nodes[i].z,
                degree,
                avg_weight);
    }
    
    printf("  Exported: %s\n", filename);
    return 1;
}

void graph3d_print_summary(const Graph3D* graph) {
    if (!graph) return;
    printf("\n=== GRAPH SUMMARY ===\n");
    printf("Nodes: %d\n", graph->node_count);
    printf("Sigma: %.3f\n", graph->sigma);
    printf("Threshold: %.3f\n", graph->threshold);
    if (graph->nodes && graph->node_count > 0) {
        printf("\nFirst 3 nodes:\n");
        int show = graph->node_count < 3 ? graph->node_count : 3;
        for (int i = 0; i < show; i++) {
            printf("  Node %d: (%.3f, %.3f, %.3f)\n", 
                   graph->nodes[i].id, 
                   graph->nodes[i].x, 
                   graph->nodes[i].y, 
                   graph->nodes[i].z);
        }
    }
    if (graph->adjacency_matrix && graph->node_count > 0) {
        printf("\nAdjacency matrix (first 5x5):\n");
        int show = graph->node_count < 5 ? graph->node_count : 5;
        for (int i = 0; i < show; i++) {
            printf("  ");
            for (int j = 0; j < show; j++) {
                printf("%.3f ", graph->adjacency_matrix[i][j]);
            }
            printf("\n");
        }
    }
    printf("======================\n\n");
}

/* ---------------- Barreling wave on the graph nodes ---------------- */

OceanParams ocean_default_params(void) {
    OceanParams p = {10.0, 1.05, 3.6, 0.6, 2.4, 0.7, 0.5, 0.0, 10.0};  /* 2.1 m wave, 0..10 m/s */
    return p;
}

/* nx*nz nodes on a regular grid in x,z (y = 0), stored in the graph's own Vec3 array. */
int graph3d_make_grid(Graph3D* graph, int nx, int nz, double size_x, double size_z) {
    if (!graph || nx < 2 || nz < 2) return 0;
    free(graph->nodes);
    graph->node_count = nx * nz;
    graph->nodes = (Vec3*)malloc((size_t)graph->node_count * sizeof(Vec3));
    if (!graph->nodes) { graph->node_count = 0; return 0; }
    for (int j = 0; j < nz; j++)
        for (int i = 0; i < nx; i++) {
            Vec3 v = vec3_create((double)i / (nx - 1) * size_x - size_x * 0.5, 0.0,
                                 (double)j / (nz - 1) * size_z - size_z * 0.5);
            v.id = j * nx + i;
            graph->nodes[v.id] = v;
        }
    return 1;
}

/* Node x,z are the rest position; vel[3*i..] gets the exact time derivative of the motion.
 * Barrel wave (travels +x): th = k x0 - w t, w = c k, ph = th + skew sin(th), g = 1 + skew cos(th)
 *   X = -Q A sin(ph), Y = A cos(ph), x = x0 + X + lean (Y + A), y = Y
 *   vy = A w g sin(ph), vx = Q A w g cos(ph) + lean vy
 * skew > 0 speeds the crest up and slows the trough; Q > 1/(kA) rolls the crest into a loop (the barrel);
 * lean tilts that loop forward so the lip is thrown over the face. Q and lean follow a Gaussian along z.
 * Two small chop waves (deep-water speed) are added on top. */
void graph3d_gerstner(Graph3D* graph, const OceanParams* p, double t, double* vel) {
    if (!graph || !graph->nodes || !p || !vel) return;
    const double PI = 3.14159265358979323846;
    const double ang[2] = {0.45, -0.60}, wl[2] = {0.45, 0.30}, am[2] = {0.05, 0.03};
    double k0 = 2.0 * PI / p->L, w0 = p->c * k0;
    #pragma omp parallel for
    for (int n = 0; n < graph->node_count; n++) {
        double x0 = graph->nodes[n].x, z0 = graph->nodes[n].z;
        double s = p->sigma_z > 0.0 ? exp(-z0 * z0 / (2.0 * p->sigma_z * p->sigma_z)) : 1.0;
        double Q = p->q_flat + (p->q_barrel - p->q_flat) * s, lean = p->lean * s;
        double th = k0 * x0 - w0 * t, ph = th + p->skew * sin(th), g = 1.0 + p->skew * cos(th);
        double Y = p->A * cos(ph);
        double x = x0 - Q * p->A * sin(ph) + lean * (Y + p->A), y = Y, z = z0;
        double vy = p->A * w0 * g * sin(ph);
        double vx = Q * p->A * w0 * g * cos(ph) + lean * vy, vz = 0.0;
        for (int m = 0; m < 2; m++) {  /* chop */
            double k = 2.0 * PI / (p->L * wl[m]), A = p->A * am[m], w = sqrt(9.81 * k), q = 0.5;
            double dx = cos(ang[m]), dz = sin(ang[m]);
            double a = k * (dx * x0 + dz * z0) - w * t, c = cos(a), sn = sin(a);
            x -= q * A * dx * sn;  z -= q * A * dz * sn;  y += A * c;
            vx += q * A * w * dx * c;  vz += q * A * w * dz * c;  vy += A * w * sn;
        }
        graph->nodes[n].x = x; graph->nodes[n].y = y; graph->nodes[n].z = z;
        vel[3 * n] = vx; vel[3 * n + 1] = vy; vel[3 * n + 2] = vz;
    }
}

/* blue (0) -> cyan -> green -> yellow -> red (1) */
static void speed_color(double t, double* r, double* g, double* b) {
    t = t < 0 ? 0 : (t > 1 ? 1 : t);
    if (t < 0.25)      { *r = 0; *g = 4 * t; *b = 1; }
    else if (t < 0.5)  { *r = 0; *g = 1; *b = 1 - 4 * (t - 0.25); }
    else if (t < 0.75) { *r = 4 * (t - 0.5); *g = 1; *b = 0; }
    else               { *r = 1; *g = 1 - 4 * (t - 0.75); *b = 0; }
}

/* OBJ: surface triangles plus one arrow per node (shaft + two barbs) pointing along the velocity, length =
 * speed * vscale, coloured on the fixed 0..vmax scale. Vertices use "v x y z r g b" (Blender reads these). */
int graph3d_export_ocean_obj(const Graph3D* graph, const double* vel, int nx, int nz, double vscale, double vmax, const char* filename) {
    if (!graph || !graph->nodes || !vel || !filename || graph->node_count != nx * nz || vmax <= 0.0) return 0;
    DEFER_FILE(fp) = fopen(filename, "w");
    if (!fp) { fprintf(stderr, "ERROR: Cannot create %s\n", filename); return 0; }
    int N = graph->node_count;
    double lo = 1e300, hi = 0.0;
    for (int n = 0; n < N; n++) {
        double s = sqrt(vel[3*n]*vel[3*n] + vel[3*n+1]*vel[3*n+1] + vel[3*n+2]*vel[3*n+2]);
        if (s < lo) lo = s;
        if (s > hi) hi = s;
    }
    fprintf(fp, "# 3DAI Engine - barreling wave | nodes %d | speed %.3f..%.3f m/s | colour 0..%.1f\n", N, lo, hi, vmax);
    for (int n = 0; n < N; n++)
        fprintf(fp, "v %.5f %.5f %.5f 0.05 0.12 0.25\n", graph->nodes[n].x, graph->nodes[n].y, graph->nodes[n].z);
    for (int n = 0; n < N; n++) {
        double px = graph->nodes[n].x, py = graph->nodes[n].y, pz = graph->nodes[n].z;
        double vx = vel[3*n], vy = vel[3*n+1], vz = vel[3*n+2], sp = sqrt(vx*vx + vy*vy + vz*vz), r, g, b;
        speed_color(sp / vmax, &r, &g, &b);
        double ux = sp > 1e-9 ? vx / sp : 1, uy = sp > 1e-9 ? vy / sp : 0, uz = sp > 1e-9 ? vz / sp : 0;
        double len = sp * vscale;
        double tx = px + ux * len, ty = py + uy * len, tz = pz + uz * len;
        /* barb side axis: u x up (or u x x when u is vertical) */
        double sx = -uz, sy = 0.0, sz = ux;
        double sl = sqrt(sx*sx + sy*sy + sz*sz);
        if (sl < 1e-6) { sx = 0; sy = -uz; sz = uy; sl = sqrt(sy*sy + sz*sz); if (sl < 1e-6) { sx = 0; sy = 1; sz = 0; sl = 1; } }
        sx /= sl; sy /= sl; sz /= sl;
        double back = 0.25 * len, side = 0.12 * len;
        const char* fmt = "v %.5f %.5f %.5f %.3f %.3f %.3f\n";
        fprintf(fp, fmt, px, py, pz, r, g, b);
        fprintf(fp, fmt, tx, ty, tz, r, g, b);
        fprintf(fp, fmt, tx - ux * back + sx * side, ty - uy * back + sy * side, tz - uz * back + sz * side, r, g, b);
        fprintf(fp, fmt, tx - ux * back - sx * side, ty - uy * back - sy * side, tz - uz * back - sz * side, r, g, b);
    }
    for (int j = 0; j + 1 < nz; j++)
        for (int i = 0; i + 1 < nx; i++) {
            int a = j * nx + i + 1, b = j * nx + i + 2, c = (j + 1) * nx + i + 2, d = (j + 1) * nx + i + 1;
            fprintf(fp, "f %d %d %d\nf %d %d %d\n", a, d, c, a, c, b);
        }
    for (int n = 0; n < N; n++) {
        int v = N + 4 * n + 1;
        fprintf(fp, "l %d %d\nl %d %d\nl %d %d\n", v, v + 1, v + 1, v + 2, v + 1, v + 3);
    }
    printf("  Exported: %s\n", filename);
    return 1;
}

int graph3d_export_ocean_csv(const Graph3D* graph, const double* vel, const char* filename) {
    if (!graph || !graph->nodes || !vel || !filename) return 0;
    DEFER_FILE(fp) = fopen(filename, "w");
    if (!fp) { fprintf(stderr, "ERROR: Cannot create %s\n", filename); return 0; }
    fprintf(fp, "id,x,y,z,vx,vy,vz,speed\n");
    for (int n = 0; n < graph->node_count; n++) {
        const double* v = vel + 3 * n;
        fprintf(fp, "%d,%.6f,%.6f,%.6f,%.6f,%.6f,%.6f,%.6f\n", n, graph->nodes[n].x, graph->nodes[n].y, graph->nodes[n].z,
                v[0], v[1], v[2], sqrt(v[0]*v[0] + v[1]*v[1] + v[2]*v[2]));
    }
    printf("  Exported: %s\n", filename);
    return 1;
}
