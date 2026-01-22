# Reverse Proxy HTTP con Caché y Autenticación  
Proyecto I – Redes (IC-7602)  
Tecnológico de Costa Rica · Verano 2025–2026

## Descripción general

Este repositorio contiene la implementación de un reverse proxy HTTP desarrollado en GNU C, con soporte de autenticación, caché HTTP respaldada por Redis y despliegue automatizado en Kubernetes mediante Helm.

El proyecto refuerza conceptos de redes, particularmente en las capas de transporte (L4) y aplicación (L7), así como el funcionamiento del protocolo HTTP/1.1, arquitecturas distribuidas, contenedorización y orquestación de servicios.

## Arquitectura de la solución

La solución está compuesta por:
- Reverse Proxy HTTP en Kubernetes.
- Redis como estado compartido y caché.
- Servicios upstream de prueba (API y sitio web).
- Exposición mediante Service NodePort.
- Configuración vía Helm Charts y ConfigMaps.

## Funcionalidades principales

- Soporte HTTP/1.1.
- Métodos GET, HEAD y POST.
- Autenticación por x-api-key.
- Autenticación con usuario, contraseña y sesión persistente en Redis.
- Caché HTTP con tamaño máximo configurable.
- Algoritmos de reemplazo:
  - LRU
  - LFU
  - FIFO
  - MRU
  - Random

## Requisitos previos

- Docker
- Kubernetes
- Helm 3.x
- kubectl

## Instalación

git clone <url-del-repositorio>
cd <nombre-del-repositorio>

docker build -t c-reverse-proxy:dev -f proxy/Dockerfile proxy

helm upgrade --install proyecto ./proyecto -n rp --create-namespace -f ./proyecto/values.yaml

## Pruebas

Las pruebas pueden realizarse con curl, wget y navegadores web para validar autenticación, caché y ruteo.