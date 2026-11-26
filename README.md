# 🌦️ Estação Meteorológica com ESP32-C3

Projeto de uma estação meteorológica desenvolvida com **ESP32-C3**, utilizando sensores para coleta de dados ambientais em tempo real. O sistema monitora diferentes condições meteorológicas e ambientais, transmitindo as informações via Wi-Fi utilizando o protocolo MQTT para um painel de monitoramento web.

### 🔧 Tecnologias e componentes
- **ESP32-C3:** processamento e comunicação dos dados.
- **DHT22:** medição de temperatura e umidade do ar.
- **BMP280:** medição de pressão atmosférica, temperatura e altitude estimada.
- **LDR:** identificação das condições de luminosidade (claro/escuro).
- **MQ-135:** monitoramento da qualidade do ar.
- **Arduino IDE / C++:** programação do microcontrolador.
- **HTML, CSS e JavaScript:** desenvolvimento do painel web.
- **MQTT:** comunicação e transmissão dos dados em tempo real.

### ⚙️ Funcionalidades
- Coleta periódica de dados dos sensores.
- Transmissão das informações via Wi-Fi e MQTT.
- Visualização das medições em um painel web.
- Monitoramento da temperatura, umidade, pressão atmosférica, altitude, luminosidade e qualidade do ar.
- Identificação do status de conexão da estação.
- Exibição do histórico recente de mensagens recebidas.
- Reconexão automática ao broker MQTT.

### 🎯 Objetivo
Desenvolver uma solução de monitoramento ambiental utilizando Internet das Coisas (IoT), integrando sensores físicos, microcontroladores e tecnologias web para coletar, transmitir e apresentar informações meteorológicas de maneira prática e acessível.

**Projeto acadêmico desenvolvido para a UNIP.**
